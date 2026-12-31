// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      directive token splicing and arm selection
// not:       constant-condition evaluation (source/directive_eval.cpp) or see source/directive.hpp
// pass:      source (before parse)
// concept:   conditional compilation

#include "source/directive.hpp"
#include "source/directive_eval.hpp"

#include "base/integer_ops.hpp"
#include "base/parse.hpp"
#include "config/builtin_layout.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace muc {
namespace {

struct Frame {
  Span opening;
  Span arm_opening;
  bool parent_active = true;
  bool active = true;
  bool taken = false;
  bool seen_else = false;
  int depth = 0;        // brace depth inside the open arm; 0 when no arm is open
  bool in_arm = false;  // an arm is currently open
  std::size_t chain_begin = kNoDirectiveArm;
  std::size_t ordinal = 0;
  std::size_t arm_index = kNoDirectiveArm;
  std::size_t parent_arm = kNoDirectiveArm;
  bool forced = false;
  std::size_t forced_ordinal = 0;
  std::uint32_t arm_id = 0;
  Span arm_brace;
  std::uint32_t token_count = 0;
};

enum class TypeKindish { Other, Int, Bool, Float };

bool all_active(const std::vector<Frame>& stack) {
  for (const Frame& frame : stack) {
    if (!frame.active) return false;
  }
  return true;
}

void report(DiagnosticSink& diag, DiagId id, Span span, std::string message) {
  Diagnostic diagnostic = make_diagnostic(id, std::move(message));
  diagnostic.primary = span;
  diag.report(std::move(diagnostic));
}

std::string directive_message(const TokenStream& tokens, const SourceManager& sources,
                              std::size_t begin, std::size_t end) {
  for (std::size_t i = begin; i < end; ++i) {
    if (tokens.tokens[i].kind == TokenKind::StringLiteral) {
      std::string_view text = sources.text(tokens.tokens[i].span);
      if (text.size() >= 2) text = text.substr(1, text.size() - 2);
      return std::string(text);
    }
  }
  return {};
}

bool has_string_literal(const TokenStream& tokens, std::size_t begin, std::size_t end) {
  for (std::size_t i = begin; i < end; ++i) {
    if (tokens.tokens[i].kind == TokenKind::StringLiteral) return true;
  }
  return false;
}

}  // namespace

namespace {

// Shared implementation. `arms` (when non-null) receives every arm, including dead ones;
// `forced` overrides chain selection so the loader can syntax-check a dead arm in context.
DirectiveSpliceResult splice_impl(const TokenStream& tokens, const SourceManager& sources,
                                  const TargetInfo& target, const BuildConfig& build,
                                  const std::map<std::string, std::string>& defines,
                                  const UnitConstMap& unit_consts, DiagnosticSink& diag,
                                  const DirectiveUseCallback& on_use,
                                  const DirectiveTypeResolver& type_resolver,
                                  std::vector<DirectiveArm>* arms,
                                  const std::vector<DirectiveForce>& forced) {
  DirectiveSpliceResult result;
  TokenStream& out = result.tokens;
  out.file = tokens.file;
  out.trivia = tokens.trivia;

  std::unordered_map<std::size_t, std::size_t> forced_ordinals;
  for (const DirectiveForce& force : forced) {
    if (force.chain_begin != kNoDirectiveArm) {
      forced_ordinals[force.chain_begin] = force.ordinal;
    }
  }

  std::vector<Frame> stack;
  std::uint32_t next_arm_id = 0;
  bool comptime_visible = false;
  std::map<std::string, DirectiveValue> user_consts;
  std::unordered_set<std::string> active_units;
  std::map<std::string, std::string> active_aliases;
  int content_depth = 0;
  std::size_t index = 0;
  std::size_t top_level_end = 0;

  // Builtins and pointer representations do not depend on the unit's declarations, so the
  // default resolver answers them without parsing the prefix. User aggregates need the load
  // layer's prefix parser.
  DirectiveTypeResolver resolver = type_resolver;
  if (!resolver) {
    resolver = [&target](const DirectiveTypeRef& type,
                         const TokenStream&) -> std::optional<DirectiveTypeLayout> {
      std::optional<BuiltinLayout> builtin;
      if (!type.is_dynamic && !type.is_weak) {
        builtin = builtin_layout(type.name, target.pointer_bits, target.pointer_align,
                                 true);
        if (!builtin.has_value() || builtin->bits == 0) return std::nullopt;
      }
      std::uint64_t bits = type.is_dynamic || type.is_weak
                               ? target.pointer_bits
                               : builtin->bits;
      std::uint32_t align = type.is_dynamic || type.is_weak
                                ? static_cast<std::uint32_t>(target.pointer_align)
                                : builtin->align;
      // The default resolver is the splice-only fallback (unit tests); production binds the
      // hir resolver, which also handles user aggregates.
      if (!type.predicate.empty()) {
        if (!builtin.has_value()) return std::nullopt;
        bool has_dynamic_array = false;
        for (const DirectiveTypeOp& op : type.ops) {
          if (op.kind == DirectiveTypeOpKind::DynamicArray) has_dynamic_array = true;
        }
        const bool reference = type.is_dynamic || has_dynamic_array;
        const bool pod = builtin->bits != 0 && !reference && !type.is_weak;
        bool result = false;
        const std::string& p = type.predicate;
        if (p == "is_class") {
          result = false;
        } else if (p == "is_value") {
          result = !reference;
        } else if (p == "is_reference") {
          result = reference;
        } else if (p == "is_const") {
          result = false;
        } else if (p == "is_pod" || p == "packed_safe") {
          result = pod;
        } else if (p == "union_member_safe") {
          result = builtin->bits != 0 && !reference && !type.is_weak;
        } else if (p == "copyable" || p == "movable" || p == "has_default" ||
                   p == "nothrow_moveable" || p == "nothrow_default" ||
                   p == "nothrow_assignable") {
          result = builtin->bits != 0;
        } else if (p == "sendable" || p == "shareable" || p == "const_shareable") {
          result = pod;
        } else if (p == "atomic_scalar" || p == "atomic_integer") {
          bool pointer = false;
          bool aggregate = false;
          for (const DirectiveTypeOp& op : type.ops) {
            if (op.kind == DirectiveTypeOpKind::Pointer) {
              pointer = true;
            } else {
              aggregate = true;
            }
          }
          const bool integer_base =
              type.name == "byte" || type.name == "char" || type.name == "short" ||
              type.name == "ushort" || type.name == "int" || type.name == "uint" ||
              type.name == "long" || type.name == "ulong";
          const bool scalar = !type.is_const && !type.is_dynamic && !type.is_weak &&
                              !has_dynamic_array && !aggregate &&
                              (integer_base || type.name == "bool" ||
                               (pointer && type.ops.size() == 1));
          result = p == "atomic_integer" ? (scalar && integer_base) : scalar;
        } else {
          return std::nullopt;
        }
        DirectiveTypeLayout predicate_layout;
        predicate_layout.bits = bits;
        predicate_layout.align = align;
        predicate_layout.predicate = result;
        return predicate_layout;
      }
      for (const DirectiveTypeOp& op : type.ops) {
        if (op.kind != DirectiveTypeOpKind::FixedArray) {
          bits = target.pointer_bits;
          align = static_cast<std::uint32_t>(target.pointer_align);
          continue;
        }
        if (bits != 0 && op.length > std::numeric_limits<std::uint64_t>::max() / bits) {
          return std::nullopt;
        }
        bits *= op.length;
      }
      return DirectiveTypeLayout{bits, align};
    };
  }

  const auto all_active_now = [&]() { return all_active(stack); };
  // Records a top-level `const T NAME = expr;` so later directives can read it (S18).
  const auto record_user_const = [&](std::size_t begin, std::size_t end) {
    std::size_t i = begin;
    while (i < end && (out.tokens[i].kind == TokenKind::KwPublic ||
                       out.tokens[i].kind == TokenKind::KwPrivate ||
                       out.tokens[i].kind == TokenKind::KwInternal ||
                       out.tokens[i].kind == TokenKind::KwExport)) {
      ++i;
    }
    if (i >= end || out.tokens[i].kind != TokenKind::KwConst) return;
    ++i;
    std::size_t equal = end;
    std::size_t semi = end;
    for (std::size_t j = i; j < end; ++j) {
      if (out.tokens[j].kind == TokenKind::Equal) equal = j;
      if (out.tokens[j].kind == TokenKind::Semicolon) {
        semi = j;
        break;
      }
    }
    if (equal == end || equal == i || out.tokens[equal - 1].kind != TokenKind::Identifier) {
      return;
    }
    const std::string name(sources.text(out.tokens[equal - 1].span));
    TypeKindish declared = TypeKindish::Other;
    int bits = 64;
    bool is_unsigned = false;
    switch (out.tokens[i].kind) {
      case TokenKind::KwInt: declared = TypeKindish::Int; bits = 32; break;
      case TokenKind::KwUInt: declared = TypeKindish::Int; bits = 32; is_unsigned = true; break;
      case TokenKind::KwLong: declared = TypeKindish::Int; bits = 64; break;
      case TokenKind::KwULong: declared = TypeKindish::Int; bits = 64; is_unsigned = true; break;
      case TokenKind::KwShort: declared = TypeKindish::Int; bits = 16; break;
      case TokenKind::KwUShort: declared = TypeKindish::Int; bits = 16; is_unsigned = true; break;
      case TokenKind::KwByte: declared = TypeKindish::Int; bits = 8; is_unsigned = true; break;
      case TokenKind::KwChar: declared = TypeKindish::Int; bits = 8; break;
      case TokenKind::KwIsize: declared = TypeKindish::Int; bits = 64; break;
      case TokenKind::KwUsize: declared = TypeKindish::Int; bits = 64; is_unsigned = true; break;
      case TokenKind::KwBool: declared = TypeKindish::Bool; break;
      case TokenKind::KwFloat: declared = TypeKindish::Float; bits = 32; break;
      case TokenKind::KwDouble: declared = TypeKindish::Float; bits = 64; break;
      default: return;
    }
    DirectiveValue value;
    if (!evaluate_directive_expression(out, sources, target, build, defines, user_consts,
                                       unit_consts, active_units, active_aliases, comptime_visible, equal + 1,
                                       semi, diag, resolver, out, top_level_end, /*quiet=*/true,
                                       value)) {
      return;
    }
    if (declared == TypeKindish::Bool) {
      if (value.kind != DirectiveValue::Kind::Bool) return;
    } else if (declared == TypeKindish::Float) {
      if (value.kind == DirectiveValue::Kind::Int) {
        value.kind = DirectiveValue::Kind::Float;
        value.floating = static_cast<double>(value.integer);
      }
      if (value.kind != DirectiveValue::Kind::Float) return;
      value.bits = bits;
      if (bits == 32) {
        value.floating = static_cast<double>(static_cast<float>(value.floating));
      }
    } else {
      if (value.kind != DirectiveValue::Kind::Int) return;
      value.bits = bits;
      value.is_unsigned = is_unsigned;
      value.integer = int_ops::wrap_integer(value.integer, bits, is_unsigned);
    }
    user_consts[name] = value;
  };
  // Records a top-level `enum Name { A, B, ... }` so `#if Color.A` and bare `A` work.
  const auto record_user_enum = [&](std::size_t begin, std::size_t end) {
    std::size_t i = begin;
    while (i < end && (out.tokens[i].kind == TokenKind::KwPublic ||
                       out.tokens[i].kind == TokenKind::KwPrivate ||
                       out.tokens[i].kind == TokenKind::KwInternal ||
                       out.tokens[i].kind == TokenKind::KwExport)) {
      ++i;
    }
    if (i >= end || out.tokens[i].kind != TokenKind::KwEnum) return;
    ++i;
    if (i >= end || out.tokens[i].kind != TokenKind::Identifier) return;
    const std::string enum_name(sources.text(out.tokens[i].span));
    ++i;
    while (i < end && out.tokens[i].kind != TokenKind::LBrace) ++i;
    if (i >= end) return;
    ++i;
    std::int64_t next_value = 0;
    std::vector<std::pair<std::string, DirectiveValue>> bare_enum_values;
    while (i < end && out.tokens[i].kind != TokenKind::RBrace) {
      if (out.tokens[i].kind != TokenKind::Identifier) {
        ++i;
        continue;
      }
      const std::string member(sources.text(out.tokens[i].span));
      ++i;
      // Find this enumerator's extent: a top-level ',' or the closing '}'.
      std::size_t member_end = i;
      int depth = 0;
      while (member_end < end) {
        const TokenKind kind = out.tokens[member_end].kind;
        if (kind == TokenKind::LParen || kind == TokenKind::LBracket ||
            kind == TokenKind::LBrace) {
          ++depth;
        } else if (kind == TokenKind::RParen || kind == TokenKind::RBracket ||
                   kind == TokenKind::RBrace) {
          if (depth == 0) break;
          --depth;
        } else if (kind == TokenKind::Comma && depth == 0) {
          break;
        }
        ++member_end;
      }
      // Numeric value: the explicit initializer when it folds, otherwise the previous + 1.
      // Needed so `#if E.B as int == 5` can cast a member to an integer.
      std::int64_t member_value = next_value;
      if (i < member_end && out.tokens[i].kind == TokenKind::Equal) {
        DirectiveValue evaluated;
        if (evaluate_directive_expression(out, sources, target, build, defines, user_consts,
                                          unit_consts, active_units, active_aliases,
                                          comptime_visible, i + 1, member_end, diag, resolver,
                                          out, top_level_end, /*quiet=*/true, evaluated) &&
            (evaluated.kind == DirectiveValue::Kind::Int ||
             evaluated.kind == DirectiveValue::Kind::Enum)) {
          member_value = evaluated.integer;
        }
      }
      // Keep the existing wrap-to-INT64_MIN sentinel that the enum validity pass diagnoses,
      // without evaluating signed overflow in the compiler itself.
      next_value = member_value == std::numeric_limits<std::int64_t>::max()
                       ? std::numeric_limits<std::int64_t>::min()
                       : member_value + 1;
      DirectiveValue value;
      value.kind = DirectiveValue::Kind::Enum;
      value.enum_type = enum_name;
      value.text = member;
      value.integer = member_value;
      user_consts[enum_name + "." + member] = value;
      DirectiveValue bare = DirectiveValue();
      bare.kind = DirectiveValue::Kind::Int;
      bare.integer = member_value;
      bare.bits = 64;
      bare.is_unsigned = false;
      user_consts[member] = bare;
      bare_enum_values.emplace_back(member, value);
      i = member_end;
      if (i < end && out.tokens[i].kind == TokenKind::Comma) ++i;
    }
    for (const auto& entry : bare_enum_values) user_consts[entry.first] = entry.second;
  };
  // `use a.b, c;` makes the constants of those units visible to later conditions.
  const auto note_use_units = [&](std::size_t begin, std::size_t end) {
    if (begin < end && (out.tokens[begin].kind == TokenKind::KwPublic ||
                        out.tokens[begin].kind == TokenKind::KwPrivate ||
                        out.tokens[begin].kind == TokenKind::KwInternal)) {
      ++begin;
    }
    if (begin >= end || out.tokens[begin].kind != TokenKind::KwUse) return;
    const auto emit_use = [&](const std::string& name, const std::string& alias,
                              std::size_t dots, Span use_span) {
      if (name == "std.comptime") comptime_visible = true;
      std::string target;
      if (on_use) {
        std::string raw(dots, '.');
        raw += name;
        target = on_use(raw, alias, use_span);
      }
      if (target.empty()) target = name;
      active_units.insert(target);
      if (!alias.empty()) active_aliases[alias] = target;
    };
    std::size_t i = begin + 1;
    while (i < end) {
      std::size_t dots = 0;
      while (i < end) {
        if (out.tokens[i].kind == TokenKind::Dot) {
          ++dots;
          ++i;
        } else if (out.tokens[i].kind == TokenKind::DotDot) {
          dots += 2;
          ++i;
        } else if (out.tokens[i].kind == TokenKind::Ellipsis) {
          dots += 3;
          ++i;
        } else {
          break;
        }
      }
      if (i >= end || out.tokens[i].kind != TokenKind::Identifier) break;
      const Span use_span = out.tokens[i].span;
      std::string name(sources.text(use_span));
      ++i;
      bool grouped = false;
      while (i + 1 < end && out.tokens[i].kind == TokenKind::Dot) {
        if (out.tokens[i + 1].kind == TokenKind::LBrace) {
          grouped = true;
          i += 2;
          break;
        }
        if (out.tokens[i + 1].kind != TokenKind::Identifier) break;
        name += ".";
        name += sources.text(out.tokens[i + 1].span);
        i += 2;
      }
      if (grouped) {
        // `use std.{vector, map};` imports each listed unit with the shared prefix.
        while (i < end && out.tokens[i].kind != TokenKind::RBrace) {
          if (out.tokens[i].kind == TokenKind::Comma) {
            ++i;
            continue;
          }
          if (out.tokens[i].kind != TokenKind::Identifier) break;
          const Span segment_span = out.tokens[i].span;
          std::string item = name + "." + std::string(sources.text(segment_span));
          ++i;
          if (i < end && out.tokens[i].kind == TokenKind::Dot) {
            // Malformed multi-segment grouped item: the parser reports it; do not
            // resolve the prefix as a unit here.
            while (i < end && out.tokens[i].kind != TokenKind::Comma &&
                   out.tokens[i].kind != TokenKind::RBrace) {
              ++i;
            }
          } else {
            std::string item_alias;
            while (i < end && out.tokens[i].kind != TokenKind::Comma &&
                   out.tokens[i].kind != TokenKind::RBrace) {
              if (out.tokens[i].kind == TokenKind::KwAs && i + 1 < end &&
                  out.tokens[i + 1].kind == TokenKind::Identifier) {
                item_alias = std::string(sources.text(out.tokens[i + 1].span));
                i += 2;
                continue;
              }
              ++i;
            }
            emit_use(item, item_alias, dots, segment_span);
          }
          if (i < end && out.tokens[i].kind == TokenKind::Comma) ++i;
        }
        if (i < end && out.tokens[i].kind == TokenKind::RBrace) ++i;
      } else {
        std::string alias;
        if (i < end && out.tokens[i].kind == TokenKind::KwAs) {
          ++i;
          if (i < end && out.tokens[i].kind == TokenKind::Identifier) {
            alias = std::string(sources.text(out.tokens[i].span));
            ++i;
          }
        }
        emit_use(name, alias, dots, use_span);
      }
      while (i < end && out.tokens[i].kind != TokenKind::Comma &&
             out.tokens[i].kind != TokenKind::Semicolon) {
        ++i;
      }
      if (i < end && out.tokens[i].kind == TokenKind::Comma) {
        ++i;
        continue;
      }
      break;
    }
  };

  // Observe complete declarations in the selected token stream. Only ordinary braces
  // introduce a scope; arm boundary braces never reach this stream. Grouped `use
  // std.{a, b};` has braces that belong to the import list, not to a content scope.
  std::size_t statement_begin = 0;
  bool in_top_level_use = false;
  const auto emit = [&](const Token& token, std::uint32_t arm = 0) {
    Token emitted = token;
    emitted.directive_arm = arm;
    out.tokens.push_back(emitted);
    if (token.kind == TokenKind::KwUse && content_depth == 0) {
      in_top_level_use = true;
    }
    if (in_top_level_use) {
      if (token.kind == TokenKind::Semicolon) {
        top_level_end = out.tokens.size();
        note_use_units(statement_begin, out.tokens.size());
        record_user_const(statement_begin, out.tokens.size());
        statement_begin = out.tokens.size();
        in_top_level_use = false;
      }
      return;
    }
    if (token.kind == TokenKind::LBrace) {
      ++content_depth;
    } else if (token.kind == TokenKind::RBrace) {
      if (content_depth > 0 && --content_depth == 0) {
        record_user_enum(statement_begin, out.tokens.size());
        top_level_end = out.tokens.size();
        statement_begin = out.tokens.size();
      }
    } else if (token.kind == TokenKind::Semicolon && content_depth == 0) {
      top_level_end = out.tokens.size();
      note_use_units(statement_begin, out.tokens.size());
      record_user_const(statement_begin, out.tokens.size());
      statement_begin = out.tokens.size();
    }
  };

  const auto splice_content = [&](std::size_t begin, std::size_t end) {
    for (std::size_t i = begin; i < end; ++i) {
      // Ordinary content after a finished arm belongs to its enclosing list, even
      // when both arm closers or a following declaration share a physical line.
      while (!stack.empty() && !stack.back().in_arm) stack.pop_back();
      const Token& content = tokens.tokens[i];
      if (!stack.empty()) {
        Frame& frame = stack.back();
        if (content.kind == TokenKind::LBrace) {
          ++frame.depth;
        } else if (content.kind == TokenKind::RBrace && --frame.depth == 0) {
          frame.in_arm = false;
          if (frame.active && !frame.forced && frame.token_count == 0 &&
              frame.arm_brace.valid()) {
            out.empty_directive_arms.push_back(
                Span{frame.arm_brace.file, frame.arm_brace.begin, content.span.end});
          }
          if (arms != nullptr && frame.arm_index != kNoDirectiveArm) {
            (*arms)[frame.arm_index].content_end = content.span;
          }
          continue;
        }
        if (!frame.active) continue;
        for (Frame& enclosing : stack) {
          if (enclosing.in_arm && enclosing.active) ++enclosing.token_count;
        }
        emit(content, frame.arm_id);
        continue;
      }
      emit(content);
    }
  };

  const auto begin_arm = [&](Frame& frame, std::size_t brace, bool active) {
    frame.arm_id = ++next_arm_id;
    frame.arm_brace = tokens.tokens[brace].span;
    frame.token_count = 0;
    if (arms == nullptr) return;
    DirectiveArm arm;
    arm.opening = frame.arm_opening;
    arm.content_begin = tokens.tokens[brace].span;
    arm.chain_begin = frame.chain_begin;
    arm.ordinal = frame.ordinal;
    arm.parent = frame.parent_arm;
    arm.active = active;
    frame.arm_index = arms->size();
    arms->push_back(arm);
  };

  while (index < tokens.tokens.size()) {
    const Token& token = tokens.tokens[index];
    if (token.kind == TokenKind::EndOfFile) {
      out.tokens.push_back(token);
      break;
    }
    const std::uint32_t line = sources.line_of(tokens.file, token.span.begin);
    std::size_t end = index + 1;
    while (end < tokens.tokens.size() && tokens.tokens[end].kind != TokenKind::EndOfFile &&
           sources.line_of(tokens.file, tokens.tokens[end].span.begin) == line) {
      ++end;
    }

    // A finished arm chain ends unless the next line continues it with `#elif`/`#else`.
    bool continues = false;
    if (token.kind == TokenKind::Hash && index + 1 < end) {
      const Token& next = tokens.tokens[index + 1];
      const std::string_view next_text =
          next.kind == TokenKind::Identifier || next.kind == TokenKind::KwElse
              ? sources.text(next.span)
              : std::string_view{};
      continues = next_text == "elif" || next.kind == TokenKind::KwElse;
    }
    if (!continues) {
      while (!stack.empty() && !stack.back().in_arm) stack.pop_back();
    }

    if (token.kind != TokenKind::Hash) {
      splice_content(index, end);
      index = end;
      continue;
    }

    if (index + 1 >= end) {
      report(diag, DiagId::DirectiveError, token.span, "empty directive");
      index = end;
      continue;
    }
    const Token& name = tokens.tokens[index + 1];
    const std::size_t body = index + 2;
    const Span name_span = name.span;
    const std::string_view text = name.kind == TokenKind::Identifier ||
                                          name.kind == TokenKind::KwIf ||
                                          name.kind == TokenKind::KwElse
                                      ? sources.text(name.span)
                                      : std::string_view{};

    const auto find_brace = [&]() -> std::size_t {
      for (std::size_t i = body; i < end; ++i) {
        if (tokens.tokens[i].kind == TokenKind::LBrace) return i;
      }
      return end;
    };
    // Consumes the arm-opening `{` (and any content after it on the same line). Arm boundary braces
    // are not emitted; nested braces are.
    const auto open_arm = [&](Frame& frame, std::size_t brace) {
      frame.in_arm = true;
      frame.depth = 1;
      splice_content(brace + 1, end);
      index = end;
    };

    if (name.kind == TokenKind::KwIf) {
      const bool parent = all_active_now();
      const std::size_t brace = find_brace();
      if (brace == end) {
        report(diag, DiagId::DirectiveError, name_span, "'#if' arm must start with '{'");
        index = end;
        continue;
      }
      const auto forced_it = forced_ordinals.find(name_span.begin);
      const bool chain_forced = forced_it != forced_ordinals.end();
      bool condition = false;
      if (parent && !chain_forced) {
        DirectiveValue value;
        if (evaluate_directive_expression(tokens, sources, target, build, defines, user_consts,
                                          unit_consts, active_units, active_aliases, comptime_visible, body,
                                          brace, diag, resolver, out, top_level_end,
                                          /*quiet=*/false, value)) {
          if (value.kind != DirectiveValue::Kind::Bool) {
            report(diag, DiagId::DirectiveError, name_span, "'#if' condition must be bool");
          } else {
            condition = value.boolean;
          }
        }
      }
      Frame frame;
      frame.opening = name_span;
      frame.arm_opening = name_span;
      frame.chain_begin = name_span.begin;
      frame.ordinal = 0;
      frame.parent_arm = stack.empty() ? kNoDirectiveArm : stack.back().arm_index;
      frame.parent_active = parent;
      if (chain_forced) {
        frame.forced = true;
        frame.forced_ordinal = forced_it->second;
        frame.active = parent && frame.forced_ordinal == 0;
        frame.taken = true;
      } else {
        frame.active = parent && condition;
        frame.taken = frame.active;
      }
      stack.push_back(frame);
      begin_arm(stack.back(), brace, stack.back().active);
      open_arm(stack.back(), brace);
      continue;
    }

    if (text == "elif") {
      if (stack.empty() || stack.back().in_arm) {
        report(diag, DiagId::DirectiveError, name_span,
               "'#elif' without a finished '#if' arm");
        index = end;
        continue;
      }
      const std::size_t brace = find_brace();
      if (brace == end) {
        report(diag, DiagId::DirectiveError, name_span, "'#elif' arm must start with '{'");
        index = end;
        continue;
      }
      Frame& frame = stack.back();
      if (frame.seen_else) {
        report(diag, DiagId::DirectiveError, name_span, "'#elif' after '#else'");
      }
      frame.ordinal += 1;
      frame.arm_opening = name_span;
      bool condition = false;
      if (frame.forced) {
        frame.active = frame.parent_active && frame.ordinal == frame.forced_ordinal;
        frame.taken = true;
      } else {
        if (frame.parent_active && !frame.taken) {
          DirectiveValue value;
          if (evaluate_directive_expression(tokens, sources, target, build, defines, user_consts,
                                            unit_consts, active_units, active_aliases, comptime_visible, body,
                                            brace, diag, resolver, out, top_level_end,
                                            /*quiet=*/false, value)) {
            if (value.kind != DirectiveValue::Kind::Bool) {
              report(diag, DiagId::DirectiveError, name_span, "'#elif' condition must be bool");
            } else {
              condition = value.boolean;
            }
          }
        }
        frame.active = frame.parent_active && !frame.taken && condition;
        frame.taken = frame.taken || frame.active;
      }
      begin_arm(frame, brace, frame.active);
      open_arm(frame, brace);
      continue;
    }

    if (name.kind == TokenKind::KwElse) {
      if (stack.empty() || stack.back().in_arm) {
        report(diag, DiagId::DirectiveError, name_span,
               "'#else' without a finished '#if' arm");
        index = end;
        continue;
      }
      const std::size_t brace = find_brace();
      if (brace == end) {
        report(diag, DiagId::DirectiveError, name_span, "'#else' arm must start with '{'");
        index = end;
        continue;
      }
      if (brace != body) {
        report(diag, DiagId::DirectiveError, tokens.tokens[body].span,
               "unexpected tokens before '#else' arm");
      }
      Frame& frame = stack.back();
      if (frame.seen_else) {
        report(diag, DiagId::DirectiveError, name_span, "duplicate '#else'");
      }
      frame.seen_else = true;
      frame.ordinal += 1;
      frame.arm_opening = name_span;
      if (frame.forced) {
        frame.active = frame.parent_active && frame.ordinal == frame.forced_ordinal;
      } else {
        frame.active = frame.parent_active && !frame.taken;
      }
      frame.taken = true;
      begin_arm(frame, brace, frame.active);
      open_arm(frame, brace);
      continue;
    }

    if (text == "endif") {
      report(diag, DiagId::DirectiveError, name_span,
             "'#endif' is not part of the language; close the arm with '}'");
      index = end;
      continue;
    }

    if (text == "error" || text == "warning" || text == "hint") {
      if (all_active_now()) {
        if (!has_string_literal(tokens, body, end)) {
          report(diag, DiagId::DirectiveMessage, name_span,
                 "diagnostic directive message must be a string literal");
        } else {
          std::string message = directive_message(tokens, sources, body, end);
          if (text == "error") {
            report(diag, DiagId::DirectiveError, name_span, message);
          } else if (text == "warning") {
            report(diag, DiagId::WarnDirectiveWarning, name_span, message);
          } else {
            report(diag, DiagId::NoteDirectiveHint, name_span, message);
          }
        }
      }
      index = end;
      continue;
    }

    if (text == "assert") {
      if (all_active_now()) {
        std::size_t colon = end;
        for (std::size_t i = body; i < end; ++i) {
          if (tokens.tokens[i].kind == TokenKind::Colon) {
            colon = i;
            break;
          }
        }
        DirectiveValue value;
        if (body >= colon) {
          // Report on the '#assert' itself: the empty range has no token of its own and its
          // begin would otherwise name a token on the next line.
          report(diag, DiagId::DirectiveError, name_span, "expected a value in directive condition");
        } else if (evaluate_directive_expression(tokens, sources, target, build, defines, user_consts,
                                          unit_consts, active_units, active_aliases, comptime_visible, body,
                                          colon, diag, resolver, out, top_level_end,
                                          /*quiet=*/false, value)) {
          if (value.kind != DirectiveValue::Kind::Bool) {
            report(diag, DiagId::DirectiveError, name_span, "'#assert' condition must be bool");
          } else if (!value.boolean) {
            if (colon + 1 < end && !has_string_literal(tokens, colon + 1, end)) {
              report(diag, DiagId::DirectiveMessage, name_span,
                     "#assert message must be a string literal");
            } else {
              std::string message = directive_message(tokens, sources, colon + 1, end);
              if (message.empty()) message = "#assert failed";
              report(diag, DiagId::AssertFalse, name_span, message);
            }
          }
        }
      }
      index = end;
      continue;
    }

    report(diag, DiagId::DirectiveError, name_span,
           "unknown directive '#" + std::string(text) + "'");
    index = end;
  }

  for (const Frame& frame : stack) {
    if (frame.in_arm) {
      report(diag, DiagId::DirectiveError, frame.opening, "unterminated '#if' arm");
      break;
    }
  }
  if (out.tokens.empty() || out.tokens.back().kind != TokenKind::EndOfFile) {
    Token eof;
    eof.kind = TokenKind::EndOfFile;
    if (!tokens.tokens.empty()) eof.span = tokens.tokens.back().span;
    out.tokens.push_back(eof);
  }
  return result;
}

}  // namespace

TokenStream splice_directives(const TokenStream& tokens, const SourceManager& sources,
                              const TargetInfo& target, const BuildConfig& build,
                              const std::map<std::string, std::string>& defines,
                              DiagnosticSink& diag, const DirectiveTypeResolver& type_resolver) {
  return splice_impl(tokens, sources, target, build, defines, UnitConstMap{}, diag, {},
                     type_resolver, nullptr, {})
      .tokens;
}

TokenStream splice_directives(const TokenStream& tokens, const SourceManager& sources,
                              const TargetInfo& target, const BuildConfig& build,
                              const std::map<std::string, std::string>& defines,
                              const UnitConstMap& unit_consts, DiagnosticSink& diag,
                              const DirectiveUseCallback& on_use,
                              const DirectiveTypeResolver& type_resolver) {
  return splice_impl(tokens, sources, target, build, defines, unit_consts, diag, on_use,
                     type_resolver, nullptr, {})
      .tokens;
}

DirectiveSpliceResult splice_directives_with_arms(
    const TokenStream& tokens, const SourceManager& sources, const TargetInfo& target,
    const BuildConfig& build, const std::map<std::string, std::string>& defines,
    const UnitConstMap& unit_consts, DiagnosticSink& diag,
    const DirectiveUseCallback& on_use,
    const DirectiveTypeResolver& type_resolver, const std::vector<DirectiveForce>& forced) {
  DirectiveSpliceResult result;
  result.tokens = splice_impl(tokens, sources, target, build, defines, unit_consts, diag,
                              on_use, type_resolver, &result.arms, forced)
                      .tokens;
  return result;
}

}  // namespace muc
