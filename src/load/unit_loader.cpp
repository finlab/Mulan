// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the unit loader
// not:       see load/unit_loader.hpp
// pass:      load
// concept:   units

#include "load/unit_loader.hpp"

#include "base/integer_ops.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "base/string_interner.hpp"
#include "config/builtin_layout.hpp"
#include "config/compiler_limits.hpp"
#include "source/directive.hpp"
#include "syntax/lex/lexer.hpp"
#include "syntax/parse/parser.hpp"

namespace muc {
namespace {

std::string canonical_key(const std::filesystem::path& path) {
  std::error_code ec;
  const auto canonical = std::filesystem::weakly_canonical(path, ec);
  std::string key = ec ? path.lexically_normal().string() : canonical.string();
#ifdef _WIN32
  for (char& ch : key) {
    if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
  }
#endif
  return key;
}

std::filesystem::path use_to_relative_path(const std::string& name) {
  std::filesystem::path relative;
  std::string segment;
  for (char ch : name) {
    if (ch == '.') {
      relative /= segment;
      segment.clear();
    } else {
      segment.push_back(ch);
    }
  }
  relative /= segment;
  relative += ".mu";
  return relative;
}

class Loader {
 public:
  Loader(const std::filesystem::path& entry, SourceManager& sources, StringInterner& interner,
         const TargetInfo& target, const BuildConfig& build,
         const std::map<std::string, std::string>& defines, DiagnosticSink& diag,
         const std::vector<std::filesystem::path>& roots, std::uint32_t max_nesting,
         const DirectiveTypeResolverWithImports& type_resolver)
      : sources_(sources),
        interner_(interner),
        target_(target),
        build_(build),
        defines_(defines),
        diag_(diag),
        entry_dir_(std::filesystem::absolute(entry).parent_path()),
        roots_(roots),
        max_nesting_(max_nesting == 0 ? 1 : max_nesting),
        type_resolver_(type_resolver) {}

  LoadedUnits run(const std::filesystem::path& entry) {
    LoadedUnits result;
    const auto index = load(entry, true);
    result.units = std::move(units_);
    result.entry_token_count = entry_token_count_;
    if (index.has_value()) {
      result.entry_index = *index;
      result.ok = true;
    }
    // Resolve the implicit prelude units from the entry unit's point of view, matching the
    // edges the loader adds while parsing the entry.
    for (std::string_view prelude_name : kPreludeUnitNames) {
      if (const auto prelude_path =
              resolve_use(std::string(prelude_name), entry_dir_);
          prelude_path.has_value()) {
        if (const auto found = done_.find(canonical_key(*prelude_path));
            found != done_.end()) {
          if (std::find(result.prelude_indices.begin(), result.prelude_indices.end(),
                        found->second) == result.prelude_indices.end()) {
            result.prelude_indices.push_back(found->second);
          }
        }
      }
    }
    return result;
  }

 private:
  void report(Span span, std::string message) {
    report(DiagId::DirectiveError, span, std::move(message));
  }
  void report(DiagId id, Span span, std::string message) {
    Diagnostic diagnostic = make_diagnostic(id, std::move(message));
    diagnostic.primary = span;
    diag_.report(std::move(diagnostic));
  }

  [[nodiscard]] std::optional<std::filesystem::path> resolve_use(
      const std::string& use, const std::filesystem::path& from_dir,
      bool* out_duplicate = nullptr, bool* out_relative_escape = nullptr) const {
    if (out_duplicate != nullptr) *out_duplicate = false;
    if (out_relative_escape != nullptr) *out_relative_escape = false;
    std::size_t dots = 0;
    while (dots < use.size() && use[dots] == '.') ++dots;
    const std::string plain = use.substr(dots);
    if (plain.empty()) return std::nullopt;
    std::error_code ec;
    const std::filesystem::path relative = use_to_relative_path(plain);
    if (dots > 0) {
      std::filesystem::path base = from_dir;
      const std::size_t levels = dots - 1;
      // Find the search root containing this unit to detect escaping its library root.
      std::filesystem::path containing_root;
      for (const std::filesystem::path& root : roots_) {
        const auto below = std::filesystem::relative(from_dir, root, ec);
        if (!ec && !below.empty() && below.string().rfind("..", 0) != 0) {
          containing_root = root;
          break;
        }
      }
      if (!containing_root.empty()) {
        const auto rel = std::filesystem::relative(from_dir, containing_root, ec);
        std::size_t depth = 0;
        if (!ec) {
          for (const auto& part : rel) {
            if (!part.empty() && part.string() != ".") ++depth;
          }
        }
        const std::size_t allowed_up = depth > 0 ? depth - 1 : 0;
        if (levels > allowed_up) {
          if (out_relative_escape != nullptr) *out_relative_escape = true;
          return std::nullopt;
        }
      }
      for (std::size_t i = 0; i < levels; ++i) base = base.parent_path();
      const std::filesystem::path candidate = base / relative;
      if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
      return std::nullopt;
    }
    // Full unit names resolve against the search roots first; a single bare name is
    // accepted as a legacy relative lookup in the current/entry directory.
    std::vector<std::filesystem::path> matches;
    std::unordered_set<std::string> seen_roots;
    for (const std::filesystem::path& root : roots_) {
      if (!seen_roots.insert(canonical_key(root)).second) continue;
      const std::filesystem::path rooted = root / relative;
      if (std::filesystem::is_regular_file(rooted, ec)) {
        const std::string key = canonical_key(rooted);
        bool duplicate = false;
        for (const auto& existing : matches) {
          if (canonical_key(existing) == key) duplicate = true;
        }
        if (!duplicate) matches.push_back(rooted);
      }
    }
    if (matches.size() > 1) {
      if (out_duplicate != nullptr) *out_duplicate = true;
      return matches.front();
    }
    if (!matches.empty()) return matches.front();
    std::filesystem::path candidate = from_dir / relative;
    if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
    candidate = entry_dir_ / relative;
    if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
    return std::nullopt;
  }

  // Top-level type names of a loaded unit, used by the parser to disambiguate declarations.
  void collect_type_names(const ast::Program& program, std::vector<std::string>& out) const {
    const auto add = [&](InternedString name) {
      if (name.valid()) out.emplace_back(interner_.view(name));
    };
    for (const ast::StructDecl* declaration : program.structs) {
      if (declaration != nullptr) add(declaration->name);
    }
    for (const ast::EnumDecl* declaration : program.enums) {
      if (declaration != nullptr) add(declaration->name);
    }
    for (const ast::UnionDecl* declaration : program.unions) {
      if (declaration != nullptr) add(declaration->name);
    }
    for (const ast::VariantDecl* declaration : program.variants) {
      if (declaration != nullptr) add(declaration->name);
    }
    for (const ast::InterfaceDecl* declaration : program.interfaces) {
      if (declaration != nullptr) add(declaration->name);
    }
    for (const ast::TypeAliasDecl* declaration : program.type_aliases) {
      if (declaration != nullptr) add(declaration->name);
    }
  }

  // Evaluates the simple integer/bool initializers a library exports to `#if` conditions.
  [[nodiscard]] UnitConstTable collect_unit_consts(const ast::Program& program) {
    UnitConstTable table;
    const auto type_shape = [&](const ast::TypeExpr* type, UnitConstValue& value) {
      if (type == nullptr || type->kind != ast::NodeKind::NamedType) return false;
      const std::string_view name =
          interner_.view(static_cast<const ast::NamedType&>(*type).name);
      if (name == "bool") {
        value.is_bool = true;
      } else if (name == "float") {
        value.is_float = true;
        value.bits = 32;
      } else if (name == "double") {
        value.is_float = true;
        value.bits = 64;
      } else if (name == "int") {
        value.bits = 32;
      } else if (name == "uint") {
        value.bits = 32;
        value.is_unsigned = true;
      } else if (name == "short") {
        value.bits = 16;
      } else if (name == "ushort") {
        value.bits = 16;
        value.is_unsigned = true;
      } else if (name == "byte") {
        value.bits = 8;
        value.is_unsigned = true;
      } else if (name == "char") {
        value.bits = 8;
      } else if (name == "ulong" || name == "usize") {
        value.bits = 64;
        value.is_unsigned = true;
      } else if (name == "long" || name == "isize") {
        value.bits = 64;
      } else {
        return false;
      }
      return true;
    };
    struct LoaderLayout {
      std::int64_t size = 0;
      std::int64_t align = 1;
      std::unordered_map<std::string, std::int64_t> offsets;
    };
    std::unordered_map<std::string, LoaderLayout> struct_layouts;
    std::unordered_set<std::string> layout_building;
    const auto align_up = [](std::int64_t value, std::int64_t align) {
      return align <= 1 ? value : ((value + align - 1) / align) * align;
    };
    const auto enum_layout = [&](const ast::EnumDecl* declaration) -> LoaderLayout {
      LoaderLayout info;
      if (declaration != nullptr && declaration->underlying != nullptr &&
          declaration->underlying->kind == ast::NodeKind::NamedType) {
        const std::string_view name = interner_.view(
            static_cast<const ast::NamedType&>(*declaration->underlying).name);
        if (const auto builtin =
                builtin_layout(name, target_.pointer_bits, target_.pointer_align, true);
            builtin.has_value()) {
          info.size = static_cast<std::int64_t>((builtin->bits + 7) / 8);
          info.align = static_cast<std::int64_t>(builtin->align);
          return info;
        }
      }
      info.size = 4;
      info.align = 4;
      return info;
    };
    std::function<std::optional<LoaderLayout>(const ast::TypeExpr*)> layout_of;
    const auto field_offsets = [&](const std::vector<ast::FieldDecl>& fields, bool is_union,
                                   const ast::LayoutSpec& layout,
                                   LoaderLayout& out) -> bool {
      bool packed = layout.packed;
      std::int64_t override_align = 0;
      if (layout.align_expr != nullptr) {
        if (layout.align_expr->kind == ast::NodeKind::IntLiteral) {
          override_align = static_cast<std::int64_t>(
              static_cast<const ast::IntLiteral&>(*layout.align_expr).value);
        }
      }
      std::int64_t offset = 0;
      std::int64_t align = 1;
      std::int64_t size = 0;
      for (const ast::FieldDecl& field : fields) {
        if (field.type == nullptr) return false;
        const auto member = layout_of(field.type);
        if (!member.has_value()) return false;
        const std::int64_t member_align = packed ? 1 : member->align;
        align = std::max(align, member_align);
        if (is_union) {
          size = std::max(size, member->size);
          if (!field.name.valid()) continue;
          out.offsets[std::string(interner_.view(field.name))] = 0;
        } else {
          offset = align_up(offset, member_align);
          if (field.name.valid()) {
            out.offsets[std::string(interner_.view(field.name))] = offset;
          }
          offset += member->size;
          size = std::max(size, offset);
        }
      }
      if (override_align > 0) align = std::max(align, override_align);
      out.align = align;
      out.size = align_up(size, align);
      return true;
    };
    layout_of = [&](const ast::TypeExpr* type) -> std::optional<LoaderLayout> {
      if (type == nullptr) return std::nullopt;
      if (type->kind == ast::NodeKind::PointerType || type->is_weak ||
          type->is_dynamic) {
        return LoaderLayout{static_cast<std::int64_t>(target_.pointer_bits / 8),
                            static_cast<std::int64_t>(target_.pointer_align), {}};
      }
      if (type->kind == ast::NodeKind::ArrayType) {
        const auto& array = static_cast<const ast::ArrayType&>(*type);
        const auto element = layout_of(array.element);
        if (!element.has_value()) return std::nullopt;
        if (array.length == nullptr) {
          return LoaderLayout{16, static_cast<std::int64_t>(target_.pointer_align), {}};
        }
        std::int64_t count = 0;
        if (array.length->kind == ast::NodeKind::IntLiteral) {
          count = static_cast<std::int64_t>(
              static_cast<const ast::IntLiteral&>(*array.length).value);
        } else {
          return std::nullopt;
        }
        return LoaderLayout{element->size * count, element->align, {}};
      }
      if (type->kind != ast::NodeKind::NamedType) return std::nullopt;
      const std::string_view name =
          interner_.view(static_cast<const ast::NamedType&>(*type).name);
      if (const auto builtin =
              builtin_layout(name, target_.pointer_bits, target_.pointer_align, true);
          builtin.has_value()) {
        if (name == "void" || name == "null") return std::nullopt;
        return LoaderLayout{static_cast<std::int64_t>((builtin->bits + 7) / 8),
                            static_cast<std::int64_t>(builtin->align), {}};
      }
      const std::string key(name);
      if (const auto found = struct_layouts.find(key); found != struct_layouts.end()) {
        return found->second;
      }
      if (layout_building.contains(key)) return std::nullopt;
      layout_building.insert(key);
      const auto finish = [&](const LoaderLayout& layout)
          -> std::optional<LoaderLayout> {
        layout_building.erase(key);
        struct_layouts[key] = layout;
        return layout;
      };
      for (const ast::StructDecl* declaration : program.structs) {
        if (declaration == nullptr || !declaration->name.valid() ||
            interner_.view(declaration->name) != name) {
          continue;
        }
        if (declaration->is_class) return finish(LoaderLayout{8, 8, {}});
        LoaderLayout info;
        if (!field_offsets(declaration->fields, false, declaration->layout, info)) {
          layout_building.erase(key);
          return std::nullopt;
        }
        return finish(info);
      }
      for (const ast::UnionDecl* declaration : program.unions) {
        if (declaration == nullptr || !declaration->name.valid() ||
            interner_.view(declaration->name) != name) {
          continue;
        }
        LoaderLayout info;
        if (!field_offsets(declaration->fields, true, declaration->layout, info)) {
          layout_building.erase(key);
          return std::nullopt;
        }
        return finish(info);
      }
      for (const ast::EnumDecl* declaration : program.enums) {
        if (declaration == nullptr || !declaration->name.valid() ||
            interner_.view(declaration->name) != name) {
          continue;
        }
        return finish(enum_layout(declaration));
      }
      layout_building.erase(key);
      return std::nullopt;
    };
    const auto normalize_integer = [](UnitConstValue& value) {
      value.integer = int_ops::wrap_integer(value.integer, value.bits, value.is_unsigned);
    };
    const auto common_unsigned = [](const UnitConstValue& lhs, const UnitConstValue& rhs) {
      return int_ops::common_unsigned(lhs.is_unsigned, lhs.bits, rhs.is_unsigned, rhs.bits);
    };
    const auto as_unsigned_bits = [](std::int64_t integer, int bits) {
      return int_ops::as_unsigned_bits(integer, bits);
    };
    // S04.5.R01.1: Mulan has no C-style small-integer promotion; operands keep their width.
    const auto promote = [](UnitConstValue value) { return value; };
    const auto eval = [&](const auto& self,
                          const ast::Expr& expr) -> std::optional<UnitConstValue> {
      using namespace ast;
      if (expr.kind == NodeKind::IntLiteral) {
        const auto& literal = static_cast<const IntLiteral&>(expr);
        UnitConstValue value;
        switch (literal.suffix) {
          case IntSuffix::U:
            value.bits = 32;
            value.is_unsigned = true;
            break;
          case IntSuffix::L: value.bits = 64; break;
          case IntSuffix::UL:
            value.bits = 64;
            value.is_unsigned = true;
            break;
          case IntSuffix::None:
            value.bits = literal.value <= 0x7FFFFFFFULL ? 32 : 64;
            break;
        }
        value.integer = static_cast<std::int64_t>(literal.value);
        return value;
      }
      if (expr.kind == NodeKind::FloatLiteral) {
        const auto& literal = static_cast<const FloatLiteral&>(expr);
        UnitConstValue value;
        value.is_float = true;
        value.bits = literal.is_float32 ? 32 : 64;
        value.floating = literal.is_float32
                             ? static_cast<double>(static_cast<float>(literal.value))
                             : literal.value;
        return value;
      }
      if (expr.kind == NodeKind::BoolLiteral) {
        UnitConstValue value;
        value.is_bool = true;
        value.boolean = static_cast<const BoolLiteral&>(expr).value;
        return value;
      }
      if (expr.kind == NodeKind::Paren) {
        return self(self, *static_cast<const ParenExpr&>(expr).inner);
      }
      if (expr.kind == NodeKind::Identifier) {
        const auto& identifier = static_cast<const IdentifierExpr&>(expr);
        const auto found = table.find(std::string(interner_.view(identifier.name)));
        if (found != table.end()) return found->second;
        return std::nullopt;
      }
      if (expr.kind == NodeKind::Field) {
        const auto& field = static_cast<const FieldExpr&>(expr);
        if (field.base != nullptr && field.base->kind == NodeKind::Identifier) {
          const auto& base = static_cast<const IdentifierExpr&>(*field.base);
          const std::string key = std::string(interner_.view(base.name)) + "." +
                                  std::string(interner_.view(field.field));
          if (const auto found = table.find(key); found != table.end()) return found->second;
        }
        return std::nullopt;
      }
      if (expr.kind == NodeKind::SizeofType) {
        const auto& size = static_cast<const SizeofTypeExpr&>(expr);
        const auto layout = layout_of(size.type);
        if (!layout.has_value()) return std::nullopt;
        UnitConstValue value;
        value.bits = static_cast<int>(target_.pointer_bits);
        value.integer = size.is_alignof ? layout->align : layout->size;
        return value;
      }
      if (expr.kind == NodeKind::SizeofExpr) {
        const auto& size = static_cast<const SizeofExpr&>(expr);
        if (size.operand == nullptr ||
            size.operand->kind != NodeKind::Identifier) {
          return std::nullopt;
        }
        const auto& identifier = static_cast<const IdentifierExpr&>(*size.operand);
        ast::NamedType synthetic(Span{}, identifier.name, false);
        const auto layout = layout_of(&synthetic);
        if (!layout.has_value()) return std::nullopt;
        UnitConstValue value;
        value.bits = static_cast<int>(target_.pointer_bits);
        value.integer = size.is_alignof ? layout->align : layout->size;
        return value;
      }
      if (expr.kind == NodeKind::Offsetof) {
        const auto& offset = static_cast<const OffsetofExpr&>(expr);
        const auto layout = layout_of(offset.type);
        if (!layout.has_value()) return std::nullopt;
        const auto found =
            layout->offsets.find(std::string(interner_.view(offset.field)));
        if (found == layout->offsets.end()) return std::nullopt;
        UnitConstValue value;
        value.bits = static_cast<int>(target_.pointer_bits);
        value.integer = found->second;
        return value;
      }
      if (expr.kind == NodeKind::Cast) {
        const auto& cast = static_cast<const CastExpr&>(expr);
        const auto operand = self(self, *cast.value);
        if (!operand.has_value()) return std::nullopt;
        UnitConstValue shape;
        if (!type_shape(cast.type, shape)) return std::nullopt;
        UnitConstValue out;
        if (shape.is_bool) {
          if (operand->is_bool) return *operand;
          if (operand->is_float) return std::nullopt;
          if (operand->is_enum && operand->integer != 0) {
            out.is_bool = true;
            out.boolean = true;
            return out;
          }
          out.is_bool = true;
          out.boolean = operand->integer != 0;
          return out;
        }
        if (shape.is_float) {
          out.is_float = true;
          out.bits = shape.bits;
          double converted = 0.0;
          if (operand->is_float) converted = operand->floating;
          else if (operand->is_bool) converted = operand->boolean ? 1.0 : 0.0;
          else converted = static_cast<double>(operand->integer);
          out.floating = shape.bits == 32
                             ? static_cast<double>(static_cast<float>(converted))
                             : converted;
          return out;
        }
        if (operand->is_bool) {
          out.integer = operand->boolean ? 1 : 0;
        } else if (operand->is_float) {
          const double raw = operand->floating;
          const double upper = std::ldexp(1.0, shape.is_unsigned ? shape.bits : shape.bits - 1);
          const double lower = shape.is_unsigned ? 0.0 : -upper;
          if (std::isnan(raw) || raw <= lower - 1.0 || raw >= upper) return std::nullopt;
          const std::int64_t truncated = static_cast<std::int64_t>(raw);
          out.integer = int_ops::wrap_integer(truncated, shape.bits, shape.is_unsigned);
        } else {
          out.integer = operand->integer;
          if (!operand->is_enum && operand->bits > shape.bits) {
            const std::int64_t min = shape.is_unsigned
                                         ? 0
                                         : int_ops::min_value(shape.bits);
            const std::uint64_t max = shape.is_unsigned
                                          ? (shape.bits >= 64
                                                 ? std::numeric_limits<std::uint64_t>::max()
                                                 : ((std::uint64_t{1} << shape.bits) - 1))
                                          : static_cast<std::uint64_t>(
                                                int_ops::max_value(shape.bits));
            const std::uint64_t value_bits =
                operand->is_unsigned
                    ? as_unsigned_bits(operand->integer, operand->bits)
                    : static_cast<std::uint64_t>(operand->integer);
            if (operand->is_unsigned) {
              if (shape.is_unsigned && value_bits > max) return std::nullopt;
              if (!shape.is_unsigned &&
                  value_bits > static_cast<std::uint64_t>(int_ops::max_value(shape.bits))) {
                return std::nullopt;
              }
            } else if (operand->integer < min ||
                       static_cast<std::uint64_t>(operand->integer) > max) {
              return std::nullopt;
            }
          }
          out.integer = int_ops::wrap_integer(out.integer, shape.bits, shape.is_unsigned);
        }
        out.bits = shape.bits;
        out.is_unsigned = shape.is_unsigned;
        return out;
      }
      if (expr.kind == NodeKind::Unary) {
        const auto& unary = static_cast<const UnaryExpr&>(expr);
        const auto operand = self(self, *unary.operand);
        if (!operand.has_value()) return std::nullopt;
        UnitConstValue value = *operand;
        if (!value.is_bool && !value.is_float) value = promote(value);
        if (unary.op == UnaryOp::LogicalNot) {
          if (!value.is_bool) return std::nullopt;
          value.boolean = !value.boolean;
          return value;
        }
        if (value.is_bool) return std::nullopt;
        if (value.is_float) {
          if (unary.op != UnaryOp::Negate) return std::nullopt;
          value.floating = -value.floating;
          if (value.bits == 32) {
            value.floating = static_cast<double>(static_cast<float>(value.floating));
          }
          return value;
        }
        if (unary.op == UnaryOp::Negate) {
          if (value.is_unsigned) {
            value.integer = static_cast<std::int64_t>(
                std::uint64_t{0} - static_cast<std::uint64_t>(value.integer));
          } else {
            if (value.integer == int_ops::min_value(value.bits)) {
              return std::nullopt;
            }
            value.integer = -value.integer;
          }
        }
        if (unary.op == UnaryOp::BitNot) {
          value.integer = ~value.integer;
          normalize_integer(value);
        }
        if (unary.op == UnaryOp::Negate) normalize_integer(value);
        return value;
      }
      if (expr.kind == NodeKind::Binary) {
        const auto& binary = static_cast<const BinaryExpr&>(expr);
        auto lhs = self(self, *binary.lhs);
        auto rhs = self(self, *binary.rhs);
        if (!lhs.has_value() || !rhs.has_value()) return std::nullopt;
        if (!lhs->is_bool && !lhs->is_float) *lhs = promote(*lhs);
        if (!rhs->is_bool && !rhs->is_float) *rhs = promote(*rhs);
        if (lhs->is_float || rhs->is_float) {
          const auto as_double = [](const UnitConstValue& operand) -> std::optional<double> {
            if (operand.is_float) return operand.floating;
            if (operand.is_bool || operand.is_enum) return std::nullopt;
            return static_cast<double>(operand.integer);
          };
          const auto left = as_double(*lhs);
          const auto right = as_double(*rhs);
          if (!left.has_value() || !right.has_value()) return std::nullopt;
          UnitConstValue value;
          switch (binary.op) {
            case BinaryOp::Add:
            case BinaryOp::Subtract:
            case BinaryOp::Multiply:
            case BinaryOp::Divide: {
              if (binary.op == BinaryOp::Divide && *right == 0.0) return std::nullopt;
              double raw = 0.0;
              if (binary.op == BinaryOp::Add) raw = *left + *right;
              if (binary.op == BinaryOp::Subtract) raw = *left - *right;
              if (binary.op == BinaryOp::Multiply) raw = *left * *right;
              if (binary.op == BinaryOp::Divide) raw = *left / *right;
              value.is_float = true;
              value.bits = std::max(lhs->bits, rhs->bits);
              value.floating = value.bits == 32
                                   ? static_cast<double>(static_cast<float>(raw))
                                   : raw;
              return value;
            }
            case BinaryOp::Equal:
            case BinaryOp::NotEqual:
            case BinaryOp::Less:
            case BinaryOp::LessEqual:
            case BinaryOp::Greater:
            case BinaryOp::GreaterEqual: {
              value.is_bool = true;
              if (binary.op == BinaryOp::Equal) value.boolean = *left == *right;
              if (binary.op == BinaryOp::NotEqual) value.boolean = *left != *right;
              if (binary.op == BinaryOp::Less) value.boolean = *left < *right;
              if (binary.op == BinaryOp::LessEqual) value.boolean = *left <= *right;
              if (binary.op == BinaryOp::Greater) value.boolean = *left > *right;
              if (binary.op == BinaryOp::GreaterEqual) value.boolean = *left >= *right;
              return value;
            }
            default: return std::nullopt;
          }
        }
        // Imported constant evaluation carries the operand's boolean payload separately
        // from its integer bits; mixing the two would fabricate a value from the default.
        const bool boolean_binary =
            binary.op == BinaryOp::LogicalAnd || binary.op == BinaryOp::LogicalOr;
        if (boolean_binary) {
          if (!lhs->is_bool || !rhs->is_bool) return std::nullopt;
        } else if (binary.op == BinaryOp::Equal || binary.op == BinaryOp::NotEqual) {
          if (lhs->is_bool != rhs->is_bool) return std::nullopt;
        } else if (lhs->is_bool || rhs->is_bool) {
          return std::nullopt;
        }
        UnitConstValue value;
        switch (binary.op) {
          case BinaryOp::LogicalAnd:
            value.is_bool = true;
            value.boolean = lhs->boolean && rhs->boolean;
            break;
          case BinaryOp::LogicalOr:
            value.is_bool = true;
            value.boolean = lhs->boolean || rhs->boolean;
            break;
          case BinaryOp::Add:
          case BinaryOp::Subtract:
          case BinaryOp::Multiply:
          case BinaryOp::Divide:
          case BinaryOp::Remainder: {
            if ((binary.op == BinaryOp::Divide || binary.op == BinaryOp::Remainder) &&
                rhs->integer == 0) {
              return std::nullopt;
            }
            const int bits = std::max(lhs->bits, rhs->bits);
            const bool is_unsigned = common_unsigned(*lhs, *rhs);
            if (is_unsigned) {
              const std::uint64_t left = as_unsigned_bits(lhs->integer, bits);
              const std::uint64_t right = as_unsigned_bits(rhs->integer, bits);
              std::uint64_t raw = 0;
              switch (binary.op) {
                case BinaryOp::Add: raw = left + right; break;
                case BinaryOp::Subtract: raw = left - right; break;
                case BinaryOp::Multiply: raw = left * right; break;
                case BinaryOp::Divide: raw = left / right; break;
                case BinaryOp::Remainder: raw = left % right; break;
                default: break;
              }
              if (bits < 64) raw &= (std::uint64_t{1} << bits) - 1;
              value.integer = static_cast<std::int64_t>(raw);
              value.bits = bits;
              value.is_unsigned = true;
            } else {
              switch (binary.op) {
                case BinaryOp::Add:
                  if (__builtin_add_overflow(lhs->integer, rhs->integer, &value.integer)) {
                    return std::nullopt;
                  }
                  break;
                case BinaryOp::Subtract:
                  if (__builtin_sub_overflow(lhs->integer, rhs->integer, &value.integer)) {
                    return std::nullopt;
                  }
                  break;
                case BinaryOp::Multiply:
                  if (__builtin_mul_overflow(lhs->integer, rhs->integer, &value.integer)) {
                    return std::nullopt;
                  }
                  break;
                case BinaryOp::Divide:
                case BinaryOp::Remainder:
                  if (lhs->integer == int_ops::min_value(bits) &&
                      rhs->integer == -1) {
                    return std::nullopt;
                  }
                  value.integer = binary.op == BinaryOp::Divide
                                      ? lhs->integer / rhs->integer
                                      : lhs->integer % rhs->integer;
                  break;
                default: break;
              }
              if (binary.op == BinaryOp::Add || binary.op == BinaryOp::Subtract ||
                  binary.op == BinaryOp::Multiply) {
                // A signed constant expression must not wrap at the operand width.
                if (!int_ops::fits_signed(value.integer, bits)) {
                  return std::nullopt;
                }
              }
              value.bits = bits;
            }
            break;
          }
          case BinaryOp::ShiftLeft:
            if (rhs->integer < 0 || rhs->integer >= lhs->bits) return std::nullopt;
            value.integer = static_cast<std::int64_t>(
                static_cast<std::uint64_t>(lhs->integer)
                << static_cast<unsigned>(rhs->integer));
            value.bits = lhs->bits;
            value.is_unsigned = lhs->is_unsigned;
            normalize_integer(value);
            break;
          case BinaryOp::ShiftRight:
            if (rhs->integer < 0 || rhs->integer >= lhs->bits) return std::nullopt;
            if (lhs->is_unsigned) {
              value.integer = static_cast<std::int64_t>(
                  static_cast<std::uint64_t>(lhs->integer) >>
                  static_cast<unsigned>(rhs->integer));
              value.bits = lhs->bits;
              value.is_unsigned = true;
            } else {
              value.integer = lhs->integer >> rhs->integer;
              value.bits = lhs->bits;
            }
            normalize_integer(value);
            break;
          case BinaryOp::BitAnd:
          case BinaryOp::BitOr:
          case BinaryOp::BitXor:
            value.bits = std::max(lhs->bits, rhs->bits);
            value.is_unsigned = common_unsigned(*lhs, *rhs);
            if (binary.op == BinaryOp::BitAnd) value.integer = lhs->integer & rhs->integer;
            if (binary.op == BinaryOp::BitOr) value.integer = lhs->integer | rhs->integer;
            if (binary.op == BinaryOp::BitXor) value.integer = lhs->integer ^ rhs->integer;
            normalize_integer(value);
            break;
          case BinaryOp::Equal:
            value.is_bool = true;
            if (lhs->is_bool) {
              value.boolean = lhs->boolean == rhs->boolean;
            } else if (common_unsigned(*lhs, *rhs)) {
              const int bits = std::max(lhs->bits, rhs->bits);
              value.boolean =
                  as_unsigned_bits(lhs->integer, bits) == as_unsigned_bits(rhs->integer, bits);
            } else {
              value.boolean = lhs->integer == rhs->integer;
            }
            break;
          case BinaryOp::NotEqual:
            value.is_bool = true;
            if (lhs->is_bool) {
              value.boolean = lhs->boolean != rhs->boolean;
            } else if (common_unsigned(*lhs, *rhs)) {
              const int bits = std::max(lhs->bits, rhs->bits);
              value.boolean =
                  as_unsigned_bits(lhs->integer, bits) != as_unsigned_bits(rhs->integer, bits);
            } else {
              value.boolean = lhs->integer != rhs->integer;
            }
            break;
          case BinaryOp::Less:
          case BinaryOp::LessEqual:
          case BinaryOp::Greater:
          case BinaryOp::GreaterEqual: {
            value.is_bool = true;
            if (common_unsigned(*lhs, *rhs)) {
              const int bits = std::max(lhs->bits, rhs->bits);
              const auto left = as_unsigned_bits(lhs->integer, bits);
              const auto right = as_unsigned_bits(rhs->integer, bits);
              if (binary.op == BinaryOp::Less) value.boolean = left < right;
              if (binary.op == BinaryOp::LessEqual) value.boolean = left <= right;
              if (binary.op == BinaryOp::Greater) value.boolean = left > right;
              if (binary.op == BinaryOp::GreaterEqual) value.boolean = left >= right;
            } else {
              if (binary.op == BinaryOp::Less) value.boolean = lhs->integer < rhs->integer;
              if (binary.op == BinaryOp::LessEqual) value.boolean = lhs->integer <= rhs->integer;
              if (binary.op == BinaryOp::Greater) value.boolean = lhs->integer > rhs->integer;
              if (binary.op == BinaryOp::GreaterEqual) value.boolean = lhs->integer >= rhs->integer;
            }
            break;
          }
          default: return std::nullopt;
        }
        return value;
      }
      return std::nullopt;
    };
    std::vector<std::string> exported;
    for (const ast::GlobalConstDecl* declaration : program.global_consts) {
      if (declaration->init == nullptr) continue;
      UnitConstValue shape;
      if (!type_shape(declaration->type, shape)) continue;
      const auto evaluated = eval(eval, *declaration->init);
      if (!evaluated.has_value()) continue;
      UnitConstValue value = *evaluated;
      if (shape.is_bool) {
        // Do not reinterpret an ill-typed integer initializer as false.
        if (!value.is_bool) continue;
        value.is_bool = true;
      } else if (shape.is_float) {
        if (value.is_bool || value.is_enum) continue;
        if (!value.is_float) {
          value.is_float = true;
          value.floating = static_cast<double>(value.integer);
        }
        value.bits = shape.bits;
        if (shape.bits == 32) {
          value.floating = static_cast<double>(static_cast<float>(value.floating));
        }
      } else {
        if (value.is_bool || value.is_float || value.is_enum) continue;
        const bool source_unsigned = value.is_unsigned;
        value.bits = shape.bits;
        value.is_unsigned = shape.is_unsigned;
        const std::uint64_t raw = static_cast<std::uint64_t>(value.integer);
        if (source_unsigned) {
          // A 64-bit unsigned constant above INT64_MAX is stored as its bit pattern in
          // UnitConstValue::integer; do not mistake that representation for a negative value.
          if (!shape.is_unsigned) {
            const std::uint64_t signed_max = value.bits >= 64
                ? static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())
                : (std::uint64_t{1} << (value.bits - 1)) - 1;
            if (raw > signed_max) continue;
          } else if (shape.bits < 64 &&
                     raw > ((std::uint64_t{1} << shape.bits) - 1)) {
            continue;
          }
        } else if (shape.is_unsigned) {
          if (value.integer < 0) continue;
          if (shape.bits < 64 &&
              static_cast<std::uint64_t>(value.integer) >
                  ((std::uint64_t{1} << shape.bits) - 1)) {
            continue;
          }
        } else if (shape.bits < 64) {
          if (!int_ops::fits_signed(value.integer, shape.bits)) continue;
        }
        normalize_integer(value);
      }
      const std::string name(interner_.view(declaration->name));
      table[name] = value;
      if (declaration->visibility == ast::Visibility::Public) {
        exported.push_back(name);
      }
    }
    for (const ast::EnumDecl* declaration : program.enums) {
      if (declaration->visibility != ast::Visibility::Public) continue;
      const std::string enum_name(interner_.view(declaration->name));
      const std::string enum_type = program.unit_name.empty()
                                        ? enum_name
                                        : program.unit_name + "." + enum_name;
      std::int64_t next_value = 0;
      for (const ast::EnumVariantDecl& variant : declaration->variants) {
        std::int64_t member_value = variant.has_value ? variant.value : next_value;
        if (variant.value_expr != nullptr) {
          const auto evaluated = eval(eval, *variant.value_expr);
          if (evaluated.has_value() && !evaluated->is_bool && !evaluated->is_float) {
            member_value = evaluated->integer;
          }
        }
        next_value = member_value == std::numeric_limits<std::int64_t>::max()
                         ? member_value
                         : member_value + 1;
        if (!variant.name.valid()) continue;
        const std::string member(interner_.view(variant.name));
        UnitConstValue value;
        value.is_enum = true;
        value.enum_type = enum_type;
        value.enum_member = member;
        value.integer = member_value;
        const std::string qualified = enum_name + "." + member;
        table[qualified] = value;
        table[member] = value;
        exported.push_back(qualified);
        exported.push_back(member);
      }
    }
    UnitConstTable result;
    for (const std::string& name : exported) result[name] = table[name];
    return result;
  }

  std::optional<std::size_t> load(const std::filesystem::path& path, bool entry) {
    const std::string key = canonical_key(path);
    if (const auto found = done_.find(key); found != done_.end()) return found->second;
    if (active_.contains(key)) {
      report(Span{}, "cyclic 'use' involving '" + path.string() + "'");
      return std::nullopt;
    }
    if (active_.size() >= max_nesting_) {
      report(Span{}, "unit dependency nesting exceeds the " +
                         std::to_string(max_nesting_) + "-level limit");
      return std::nullopt;
    }
    if (units_.size() >= kMaxUnits) {
      report(DiagId::UnitLimit, Span{},
             "program uses more than " + std::to_string(kMaxUnits) + " units");
      return std::nullopt;
    }

    auto loaded = sources_.load_file(path);
    if (!loaded) {
      Diagnostic diagnostic = make_diagnostic(
          loaded.error().kind == LoadErrorKind::NotFound
              ? DiagId::SourceNotFound
              : (loaded.error().kind == LoadErrorKind::TooLarge ? DiagId::SourceTooLarge
                                                                : DiagId::SourceIo),
          loaded.error().message);
      diag_.report(std::move(diagnostic));
      return std::nullopt;
    }
    const FileId file = loaded.value();

    TokenStream tokens = Lexer(sources_, file, diag_).tokenize();
    const std::size_t errors_before = diag_.error_count();
    active_.insert(key);
    struct ActiveKeyGuard {
      std::unordered_set<std::string>& set;
      std::string key;
      ~ActiveKeyGuard() { set.erase(key); }
    } active_key_guard{active_, key};

    // Resolve each active import as the splicer encounters it. Its exported constants
    // are then available to later conditions, and the parser gets its type names.
    const std::filesystem::path from_dir = std::filesystem::absolute(path).parent_path();
    UnitConstMap unit_consts;
    std::vector<std::string> imported_types;
    std::vector<std::size_t> used_units;
    std::vector<std::string> current_used_unit_names;
    std::vector<std::pair<std::string, std::string>> current_aliases;
    std::vector<UnitUseAlias> use_aliases;
    const auto add_current_used_name = [&](const std::string& name) {
      if (std::find(current_used_unit_names.begin(), current_used_unit_names.end(), name) ==
          current_used_unit_names.end()) {
        current_used_unit_names.push_back(name);
      }
    };

    // The core prelude units (kPreludeUnitNames) are implicit `use`s for every unit: they
    // provide the compiler-facing types/contracts. Units that are themselves prelude units
    // do not get implicit edges to the set (that would be a load cycle).
    bool is_prelude = false;
    std::vector<std::filesystem::path> prelude_paths;
    for (std::string_view prelude_name : kPreludeUnitNames) {
      if (const auto prelude_path = resolve_use(std::string(prelude_name), from_dir);
          prelude_path.has_value()) {
        if (canonical_key(*prelude_path) == key) is_prelude = true;
        prelude_paths.push_back(*prelude_path);
      }
    }
    for (std::string_view support_name : kPreludeSupportUnitNames) {
      if (const auto support_path = resolve_use(std::string(support_name), from_dir);
          support_path.has_value() && canonical_key(*support_path) == key) {
        is_prelude = true;
      }
    }
    const auto add_used_unit = [&](std::size_t index) {
      if (std::find(used_units.begin(), used_units.end(), index) == used_units.end()) {
        used_units.push_back(index);
      }
    };
    // --eh=none cannot lower the prelude's throw paths, so implicit prelude edges are
    // omitted in that mode; explicit `use` still reports E_EH_DISABLED for the throw sites.
    if (build_.exception_mode != ExceptionMode::None && !is_prelude) {
      for (const std::filesystem::path& prelude_path : prelude_paths) {
        if (active_.contains(canonical_key(prelude_path))) continue;
        if (const auto index = load(prelude_path, false)) {
          add_used_unit(*index);
          add_current_used_name(units_[*index].unit_name);
          collect_type_names(units_[*index].program, imported_types);
        }
      }
    }

    const DirectiveUseCallback on_use = [&](std::string_view raw_name,
                                            std::string_view alias,
                                            Span use_span) -> std::string {
      if (raw_name == "std.comptime" || raw_name == ".std.comptime") {
        if (!alias.empty()) {
          report(DiagId::SemaUnsupported, use_span,
                 "built-in unit 'std.comptime' cannot be aliased");
        }
        return "std.comptime";
      }
      {
        const std::string_view file_text = sources_.text(use_span.file);
        std::size_t end = use_span.begin;
        while (end < file_text.size() && file_text[end] != ';' &&
               file_text[end] != '\n') {
          ++end;
        }
        const std::string_view rest =
            file_text.substr(use_span.begin, end - use_span.begin);
        if (rest.find('/') != std::string_view::npos ||
            rest.find('\\') != std::string_view::npos ||
            rest.find(".mu") != std::string_view::npos) {
          return {};
        }
      }
      std::string use(raw_name);
      std::size_t dot_prefix = 0;
      while (dot_prefix < use.size() && use[dot_prefix] == '.') ++dot_prefix;
      const std::string plain = use.substr(dot_prefix);
      if (plain.find('/') != std::string::npos ||
          plain.find('\\') != std::string::npos ||
          plain.find('/') != std::string::npos ||
          (plain.size() >= 3 && plain.ends_with(".mu")) ||
          plain.find("..") != std::string::npos) {
        report(DiagId::UseFilesystemPath, use_span,
               "use syntax must be a unit name, not a filesystem path: '" + use + "'");
        return {};
      }
      bool duplicate = false;
      bool escaped = false;
      const auto resolved = resolve_use(use, from_dir, &duplicate, &escaped);
      if (escaped) {
        report(DiagId::UseRelativeEscape, use_span,
               "relative use escapes its library root: '" + use + "'");
        return {};
      }
      if (duplicate) {
        report(DiagId::UnitDuplicate, use_span,
               "unit '" + plain + "' exists in multiple search roots");
        return {};
      }
      if (!resolved) {
        report(use_span, "cannot resolve use '" + plain + "'");
        return {};
      }
      if (const auto index = load(*resolved, false)) {
        add_used_unit(*index);
        const std::string canonical = units_[*index].unit_name;
        add_current_used_name(canonical);
        if (!unit_consts.contains(canonical)) {
          const auto& program = units_[*index].program;
          unit_consts.emplace(canonical, collect_unit_consts(program));
          collect_type_names(program, imported_types);
        }
        if (!alias.empty()) {
          if (!current_aliases.empty() &&
              std::any_of(current_aliases.begin(), current_aliases.end(),
                          [&](const auto& entry) { return entry.first == alias; })) {
            report(DiagId::SemaDuplicateName, use_span,
                   "duplicate unit alias '" + std::string(alias) + "'");
          } else {
            use_aliases.push_back(UnitUseAlias{std::string(alias), *index});
            current_aliases.emplace_back(std::string(alias), canonical);
          }
        }
        return canonical;
      }
      return {};
    };
    DirectiveTypeResolver bound_resolver;
    if (type_resolver_) {
      bound_resolver = [this, &imported_types, &current_used_unit_names, &current_aliases](
                           const DirectiveTypeRef& type, const TokenStream& prefix)
          -> std::optional<DirectiveTypeLayout> {
        DirectiveImportedUnits units;
        units.reserve(units_.size());
        for (const UnitSource& unit : units_) {
          DirectiveImportedUnit entry;
          entry.name = unit.unit_name;
          entry.program = &unit.program;
          entry.used_unit_names.reserve(unit.used_units.size());
          for (const std::size_t used : unit.used_units) {
            entry.used_unit_names.push_back(units_[used].unit_name);
          }
          entry.aliases.reserve(unit.use_aliases.size());
          for (const UnitUseAlias& alias : unit.use_aliases) {
            entry.aliases.emplace_back(alias.alias, units_[alias.target].unit_name);
          }
          units.push_back(std::move(entry));
        }
        return type_resolver_(type, prefix, imported_types, units,
                              current_used_unit_names, current_aliases);
      };
    }
    TokenStream raw_tokens = std::move(tokens);
    DirectiveSpliceResult spliced = splice_directives_with_arms(
        raw_tokens, sources_, target_, build_, defines_, unit_consts, diag_, on_use,
        bound_resolver);
    tokens = std::move(spliced.tokens);
    // A unit header cannot be wrapped in a conditional arm (S15.3.R01.3): the splicer
    // would otherwise make a conditional header look like an unconditional first token.
    for (const Token& raw_token : raw_tokens.tokens) {
      if (raw_token.kind != TokenKind::KwUnit) continue;
      for (const DirectiveArm& arm : spliced.arms) {
        if (arm.content_begin.file != raw_token.span.file ||
            arm.content_end.file != raw_token.span.file) {
          continue;
        }
        if (raw_token.span.begin > arm.content_begin.begin &&
            raw_token.span.end < arm.content_end.end) {
          report(DiagId::UnitHeaderPosition, raw_token.span,
                 "unit header cannot be wrapped in '#if'");
          break;
        }
      }
    }
    Parser parser(tokens, sources_, interner_, diag_, max_nesting_, imported_types);
    ast::Program program = parser.parse_program();
    if (diag_.error_count() > errors_before) return std::nullopt;

    // Dead arms must still pass a syntax check (18 S18.4.R04.1). Re-splice with the arm and
    // its ancestors forced, then parse the result into a scratch sink: the live parse was
    // clean, so anything new comes from content the real configuration dropped. The splice
    // runs with an empty on_use and its own sink so dead `use`/`#error` effects stay out.
    if (!spliced.arms.empty()) {
      std::set<std::tuple<int, std::uint32_t, std::uint32_t, std::uint32_t, std::string>> reported;
      const std::vector<std::string> no_imports;
      for (std::size_t arm_index = 0; arm_index < spliced.arms.size(); ++arm_index) {
        if (spliced.arms[arm_index].active) continue;
        std::vector<DirectiveForce> forces;
        for (std::size_t arm = arm_index;
             arm != kNoDirectiveArm && arm < spliced.arms.size();
             arm = spliced.arms[arm].parent) {
          forces.push_back(
              {spliced.arms[arm].chain_begin, spliced.arms[arm].ordinal});
        }
        DiagnosticSink splice_scratch;
        DirectiveSpliceResult forced = splice_directives_with_arms(
            raw_tokens, sources_, target_, build_, defines_, unit_consts, splice_scratch, {},
            bound_resolver, forces);
        DiagnosticSink parse_scratch;
        Parser dead_parser(forced.tokens, sources_, interner_, parse_scratch, max_nesting_,
                           no_imports);
        (void)dead_parser.parse_program();
        for (const Diagnostic& diagnostic : parse_scratch.diagnostics()) {
          if (!diagnostic.primary.has_value()) continue;
          const Span& span = *diagnostic.primary;
          auto record = std::make_tuple(static_cast<int>(diagnostic.id),
                                        span.file.value(), span.begin, span.end,
                                        diagnostic.message);
          if (!reported.insert(std::move(record)).second) continue;
          diag_.report(diagnostic);
        }
      }
      if (diag_.error_count() > errors_before) return std::nullopt;
    }
    if (entry) entry_token_count_ = tokens.tokens.empty() ? 0 : tokens.tokens.size() - 1;

    // The canonical full name is the path below the search root; an explicit header name
    // only has to match the file stem (S15.3.R01.3). It is needed before resolving the unit
    // gates of `use` dependencies.
    std::error_code relative_ec;
    std::filesystem::path name_path =
        std::filesystem::relative(path, entry_dir_, relative_ec);
    bool under_search_root = false;
    bool root_is_entry_dir = false;
    for (const std::filesystem::path& root : roots_) {
      relative_ec.clear();
      if (const auto below = std::filesystem::relative(path, root, relative_ec);
          !relative_ec && !below.empty() && below.string().rfind("..", 0) != 0) {
        name_path = below;
        under_search_root = true;
        root_is_entry_dir = canonical_key(root) == canonical_key(entry_dir_);
        break;
      }
    }
    {
      std::vector<std::string> segments;
      for (const auto& segment : name_path) {
        const std::string part = segment.string();
        if (!part.empty()) segments.push_back(part);
      }
      // S15.3.R01.2/R01.7: an entry file must sit in a library's top-level directory
      // (`<root>/<library>/<entry>.mu`), not directly under the search root or in a
      // library subdirectory. A search root equal to the entry directory is the implicit
      // library exception.
      if (entry && under_search_root && !root_is_entry_dir && segments.size() != 2) {
        report(DiagId::UnitFileOutsideLibrary, sources_.full_span(file),
               "entry unit file must be in a library's top-level directory");
        return std::nullopt;
      }
      for (std::size_t i = 0; i < segments.size(); ++i) {
        std::string part = segments[i];
        const bool is_file = i + 1 == segments.size();
        if (is_file && part.ends_with(".mu")) part.resize(part.size() - 3);
        if (part.find('.') != std::string::npos) {
          report(DiagId::FlatUnitFile, sources_.full_span(file),
                 "dotted unit file/directory names are not allowed: '" + part + "'");
          return std::nullopt;
        }
        bool valid = !part.empty() &&
                     (std::isalpha(static_cast<unsigned char>(part[0])) || part[0] == '_');
        for (std::size_t c = 1; valid && c < part.size(); ++c) {
          valid = std::isalnum(static_cast<unsigned char>(part[c])) || part[c] == '_';
        }
        if (!valid) {
          report(DiagId::UnitNameInvalid, sources_.full_span(file),
                 "unit path segment is not a valid identifier: '" + part + "'");
          return std::nullopt;
        }
      }
    }
    std::string full_name;
    {
      std::string stem;
      for (const auto& segment : name_path) {
        const std::string part = segment.string();
        if (part.empty()) continue;
        if (!full_name.empty()) full_name += ".";
        const std::string without_ext =
            part.ends_with(".mu") ? part.substr(0, part.size() - 3) : part;
        full_name += without_ext;
        stem = without_ext;
      }
      if (!program.unit_name.empty() && program.unit_name != stem) {
        Span header_span = sources_.full_span(file);
        for (std::size_t i = 0; i + 1 < raw_tokens.tokens.size(); ++i) {
          if (raw_tokens.tokens[i].kind != TokenKind::KwUnit) continue;
          header_span = raw_tokens.tokens[i + 1].kind == TokenKind::Identifier
                            ? raw_tokens.tokens[i + 1].span
                            : raw_tokens.tokens[i].span;
          break;
        }
        Diagnostic diagnostic = make_diagnostic(
            DiagId::UnitHeaderNameMismatch,
            "unit name '" + program.unit_name + "' does not match file stem '" + stem + "'");
        diagnostic.primary = header_span;
        diag_.report(std::move(diagnostic));
        return std::nullopt;
      }
      program.unit_name = full_name;
    }
    const auto library_of = [](const std::string& unit_name) {
      return unit_library(unit_name);
    };

    bool deps_ok = true;
    for (const std::size_t dependency : used_units) {
      // Unit gates (S15.3.R02.3): private units cannot be used; internal units only from
      // the same library.
      const UnitSource& target = units_[dependency];
      if (target.program.unit_visibility == ast::Visibility::Private) {
        report(DiagId::UnitVisibilityUse, sources_.full_span(file),
               "unit '" + target.unit_name + "' is private");
        deps_ok = false;
        continue;
      }
      if (target.program.unit_visibility == ast::Visibility::Internal &&
          library_of(target.unit_name) != library_of(full_name)) {
        report(DiagId::UnitVisibilityUse, sources_.full_span(file),
               "unit '" + target.unit_name + "' is internal to library '" +
                   library_of(target.unit_name) + "'");
        deps_ok = false;
        continue;
      }
    }
    if (!deps_ok) return std::nullopt;

    if (units_.size() >= kMaxUnits) {
      report(DiagId::UnitLimit, sources_.full_span(file),
             "program uses more than " + std::to_string(kMaxUnits) + " units");
      return std::nullopt;
    }
    UnitSource unit;
    unit.path = path;
    unit.used_units = std::move(used_units);
    unit.use_aliases = std::move(use_aliases);
    unit.unit_name = full_name;
    unit.program = std::move(program);
    const auto index = units_.size();
    units_.push_back(std::move(unit));
    done_.emplace(key, index);
    return index;
  }

  SourceManager& sources_;
  StringInterner& interner_;
  const TargetInfo& target_;
  const BuildConfig& build_;
  const std::map<std::string, std::string>& defines_;
  DiagnosticSink& diag_;
  std::filesystem::path entry_dir_;
  std::vector<std::filesystem::path> roots_;
  std::uint32_t max_nesting_ = kDefaultMaxNesting;
  const DirectiveTypeResolverWithImports& type_resolver_;
  std::vector<UnitSource> units_;
  std::unordered_map<std::string, std::size_t> done_;
  std::unordered_set<std::string> active_;
  std::size_t entry_token_count_ = 0;
};

}  // namespace

std::string unit_library(std::string_view unit_name) {
  const std::size_t dot = unit_name.find('.');
  return std::string(dot == std::string_view::npos ? std::string_view{}
                                                   : unit_name.substr(0, dot));
}

LoadedUnits load_units(const std::filesystem::path& entry, SourceManager& sources,
                       StringInterner& interner, const TargetInfo& target,
                       const BuildConfig& build,
                       const std::map<std::string, std::string>& defines,
                       DiagnosticSink& diag,
                       const std::vector<std::filesystem::path>& roots,
                       std::uint32_t max_nesting,
                       const DirectiveTypeResolverWithImports& type_resolver) {
  return Loader(entry, sources, interner, target, build, defines, diag, roots, max_nesting,
                type_resolver)
      .run(entry);
}

}  // namespace muc
