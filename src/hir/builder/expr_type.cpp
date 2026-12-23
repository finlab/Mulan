// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      expression type guessing and constructor selection
// not:       expression lowering
// pass:      sema → hir
// concept:   expression type inference

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

#include "base/integer_ops.hpp"
#include "base/parse.hpp"
#include "base/string_interner.hpp"
#include "hir/hir_references.hpp"
#include "load/unit_loader.hpp"

namespace muc {

using namespace hir_detail;

std::optional<TypeId> HirBuilder::guess_expr_type(const ast::Expr& expr) {
  switch (expr.kind) {
    case ast::NodeKind::IntLiteral: {
      const auto& literal = static_cast<const ast::IntLiteral&>(expr);
      switch (literal.suffix) {
        case IntSuffix::U: return types_.uint_type();
        case IntSuffix::L: return types_.long_type();
        case IntSuffix::UL: return types_.ulong_type();
        default:
          if (literal.value <=
              static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())) {
            return types_.int_type();
          }
          if (literal.value <=
              static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            return types_.long_type();
          }
          return types_.int_type();
      }
    }
    case ast::NodeKind::FloatLiteral:
      return static_cast<const ast::FloatLiteral&>(expr).is_float32
                 ? types_.float_type()
                 : types_.double_type();
    case ast::NodeKind::BoolLiteral: return types_.bool_type();
    case ast::NodeKind::CharLiteral: return types_.char_type();
    case ast::NodeKind::StringLiteral: {
      const auto& literal = static_cast<const ast::StringLiteral&>(expr);
      if (literal.prefix == StringPrefix::C) {
        return types_.pointer_to(types_.const_type(types_.char_type()));
      }
      return string_type_;
    }
    case ast::NodeKind::NullLiteral: return types_.null_type();
    case ast::NodeKind::Paren:
      return guess_expr_type(*static_cast<const ast::ParenExpr&>(expr).inner);
    case ast::NodeKind::This:
      if (!current_this_.valid() || !current_method_owner_.valid()) return std::nullopt;
      return current_method_owner_;
    case ast::NodeKind::Identifier: {
      const auto& identifier = static_cast<const ast::IdentifierExpr&>(expr);
      if (const auto local = find_local(identifier.name); local.has_value()) {
        const hir::HirLocal& info = current_->locals[local->value()];
        // A `ref`/`const ref` parameter is a pointer internally, but an expression that
        // names it reads the referent (S06.4). `this` stays the receiver pointer.
        if (local != current_this_ && info.is_ref && types_.is_pointer(info.type)) {
          return types_.unqualified(types_.info(info.type).element);
        }
        return info.type;
      }
      if (const auto external = find_extern_var(identifier.name, expr.span);
          external.has_value()) {
        return external->type;
      }
      if (const auto builtin = comptime_constant(identifier.name); builtin.has_value()) {
        return builtin->type;
      }
      if (const auto manifest = find_manifest(identifier.name, expr.span, false);
          manifest.has_value()) {
        return manifest->type;
      }
      if (current_this_.valid() &&
          (types_.is_struct(current_method_owner_) ||
           types_.is_class(current_method_owner_))) {
        for (const StructField& field : types_.info(current_method_owner_).fields) {
          if (field.name == interner_.view(identifier.name)) return field.type;
        }
      }
      return std::nullopt;
    }
    case ast::NodeKind::Call: {
      const auto& call = static_cast<const ast::CallExpr&>(expr);
      if (call.callee->kind == ast::NodeKind::Field) {
        const auto& member = static_cast<const ast::FieldExpr&>(*call.callee);
        const auto base = guess_expr_type(*member.base);
        if (!base.has_value()) return std::nullopt;
        if (types_.is_variant(*base) &&
            variant_alt(*base, interner_.view(member.field)).has_value()) {
          return base;
        }
        const auto method = find_method(*base, member.field);
        if (method.has_value()) return unit_.function(*method).return_type;
        if (const auto promote = find_promote_member(*base, interner_.view(member.field));
            !is_this_expr(member.base) && promote.has_value() &&
            promoted_member_visible(*promote) &&
            !container_has_member(*base, interner_.view(member.field))) {
          if (promote->is_field) {
            const TypeInfo& source =
                types_.info(types_.unqualified(promote->source_type));
            if (promote->source_field_index < source.fields.size()) {
              const TypeId field_type = source.fields[promote->source_field_index].type;
              if (types_.is_function_pointer(field_type) ||
                  types_.is_delegate(field_type)) {
                return types_.info(field_type).element;
              }
            }
            return std::nullopt;
          }
          if (types_.is_interface_value(promote->source_type)) {
            const TypeId interface_type = types_.is_dynamic_interface(promote->source_type)
                                              ? types_.info(promote->source_type).element
                                              : promote->source_type;
            if (const std::vector<InterfaceSig>* signatures =
                    interface_signatures(interface_type);
                signatures != nullptr) {
              for (const InterfaceSig& signature : *signatures) {
                if (signature.name != member.field) continue;
                return substitute_self_type(signature.return_type, interface_type);
              }
            }
            return std::nullopt;
          }
          if (const auto source_method = find_method(promote->source_type, member.field);
              source_method.has_value()) {
            return unit_.function(*source_method).return_type;
          }
        }
        return std::nullopt;
      }
      if (call.callee->kind == ast::NodeKind::TypeName) {
        const auto& type_name = static_cast<const ast::TypeNameExpr&>(*call.callee);
        return type_name.type != nullptr ? std::optional<TypeId>(lower_type(*type_name.type))
                                         : std::nullopt;
      }
      if (call.callee->kind != ast::NodeKind::Identifier) return std::nullopt;
      const auto& callee = static_cast<const ast::IdentifierExpr&>(*call.callee);
      if (const auto type = peek_type(interner_.view(callee.name));
          type.has_value()) {
        return type;
      }
      if (aliases_.contains(std::string(interner_.view(callee.name)))) {
        const auto alias = find_alias(interner_.view(callee.name), expr.span);
        if (alias.has_value()) {
          return expand_alias(*alias, {}, {}, expr.span);
        }
      }
      if (const auto functions = function_symbols_.find(callee.name);
          functions != function_symbols_.end() && !functions->second.empty()) {
        // Prefer a visible Mulan declaration over same-named C externs (e.g. the math
        // wrappers over stdlib's extern `abs(int)`); externs are the fallback only when
        // no generic declarations of the name shadow them.
        const hir::HirFunction* fallback = nullptr;
        for (const FunctionSymbol& symbol : functions->second) {
          if (!symbol.id.valid() || symbol.id.value() >= unit_.functions.size()) continue;
          if (!can_see(symbol.unit, symbol.visibility)) continue;
          const hir::HirFunction& fn = unit_.function(symbol.id);
          if (!fn.is_extern && !fn.is_export) return fn.return_type;
          if (fallback == nullptr) fallback = &fn;
        }
        const bool generic_shadows =
            call.type_args.empty() &&
            !find_generic_functions(std::string(interner_.view(callee.name))).empty();
        if (fallback != nullptr && !generic_shadows) return fallback->return_type;
      }
      if (call.type_args.empty()) {
        const auto candidates =
            find_generic_functions(std::string(interner_.view(callee.name)));
        if (const auto* generic = pick_generic_function(candidates, call)) {
          const ast::FuncDecl* declaration = generic->declaration;
          if (declaration != nullptr &&
              declaration->params.size() == call.args.size() &&
              declaration->return_type != nullptr) {
            const auto saved = type_bindings_;
            bool ok = true;
            for (std::size_t i = 0; i < call.args.size() && ok; ++i) {
              const ast::TypeExpr* param = declaration->params[i].type;
              if (param == nullptr || param->kind != ast::NodeKind::NamedType) {
                continue;
              }
              const auto& named = static_cast<const ast::NamedType&>(*param);
              if (std::find(declaration->type_params.begin(),
                            declaration->type_params.end(),
                            named.name) == declaration->type_params.end()) {
                continue;
              }
              const auto argument = guess_expr_type(*call.args[i]);
              if (!argument.has_value()) {
                ok = false;
                break;
              }
              type_bindings_[named.name] = *argument;
            }
            if (ok) {
              std::unordered_map<InternedString, TypeId> inferred;
              for (const auto& [parameter, type] : type_bindings_) {
                if (std::find(declaration->type_params.begin(),
                              declaration->type_params.end(),
                              parameter) != declaration->type_params.end()) {
                  inferred.emplace(parameter, type);
                }
              }
              infer_constraint_bindings(*declaration, inferred);
              for (const auto& [parameter, type] : inferred) {
                if (!type_bindings_.contains(parameter)) type_bindings_[parameter] = type;
              }
              const std::function<bool(const ast::TypeExpr*)> unbound =
                  [&](const ast::TypeExpr* type) -> bool {
                if (type == nullptr) return false;
                if (type->kind == ast::NodeKind::NamedType) {
                  const auto& named = static_cast<const ast::NamedType&>(*type);
                  for (std::size_t i = 0; i < declaration->type_params.size(); ++i) {
                    if (declaration->type_params[i] != named.name) continue;
                    if (i < declaration->value_params.size() &&
                        declaration->value_params[i]) {
                      return false;
                    }
                    return !type_bindings_.contains(named.name);
                  }
                  return false;
                }
                if (type->kind == ast::NodeKind::GenericType) {
                  for (const ast::TypeExpr* argument :
                       static_cast<const ast::GenericType&>(*type).args) {
                    if (unbound(argument)) return true;
                  }
                  return false;
                }
                if (type->kind == ast::NodeKind::PointerType) {
                  return unbound(static_cast<const ast::PointerType&>(*type).element);
                }
                if (type->kind == ast::NodeKind::ArrayType) {
                  return unbound(static_cast<const ast::ArrayType&>(*type).element);
                }
                if (type->kind == ast::NodeKind::FunctionType) {
                  const auto& function = static_cast<const ast::FunctionType&>(*type);
                  for (const ast::TypeExpr* parameter : function.params) {
                    if (unbound(parameter)) return true;
                  }
                  return unbound(function.return_type);
                }
                return false;
              };
              if (!type_bindings_.empty() && !unbound(declaration->return_type)) {
                const TypeId result = lower_type(*declaration->return_type);
                type_bindings_ = saved;
                return result;
              }
            }
            type_bindings_ = saved;
          }
        }
      }
      if (!call.type_args.empty()) {
        const auto candidates =
            find_generic_functions(std::string(interner_.view(callee.name)));
        if (const auto* generic = pick_generic_function(candidates, call)) {
          const ast::FuncDecl* declaration = generic->declaration;
          if (declaration != nullptr &&
              declaration->type_params.size() == call.type_args.size() &&
              declaration->return_type != nullptr) {
            const auto saved = type_bindings_;
            for (std::size_t i = 0; i < call.type_args.size(); ++i) {
              if (call.type_args[i] != nullptr) {
                type_bindings_[declaration->type_params[i]] =
                    lower_type(*call.type_args[i]);
              }
            }
            const TypeId result = lower_type(*declaration->return_type);
            type_bindings_ = saved;
            return result;
          }
        }
      }
      return std::nullopt;
    }
    case ast::NodeKind::Field: {
      const auto& field = static_cast<const ast::FieldExpr&>(expr);
      const auto base = guess_expr_type(*field.base);
      if (!base.has_value()) return std::nullopt;
      if (types_.is_variant(*base) &&
          variant_alt(*base, interner_.view(field.field)).has_value()) {
        return base;
      }
      const TypeKind kind = types_.kind(*base);
      if (kind != TypeKind::Struct && kind != TypeKind::Class &&
          kind != TypeKind::Union) {
        return std::nullopt;
      }
      for (const StructField& candidate : types_.info(*base).fields) {
        if (candidate.name == interner_.view(field.field)) return candidate.type;
      }
      if (const auto promoted = find_promoted_field(*base, interner_.view(field.field));
          promoted.has_value()) {
        return promoted->type;
      }
      if (const auto promote = find_promote_member(*base, interner_.view(field.field));
          !is_this_expr(field.base) && promote.has_value() &&
          promote->is_field && promoted_member_visible(*promote) &&
          !container_has_member(*base, interner_.view(field.field))) {
        const TypeInfo& source = types_.info(types_.unqualified(promote->source_type));
        if (promote->source_field_index < source.fields.size()) {
          return source.fields[promote->source_field_index].type;
        }
      }
      return std::nullopt;
    }
    case ast::NodeKind::Cast: {
      const auto& cast = static_cast<const ast::CastExpr&>(expr);
      return cast.type != nullptr ? std::optional<TypeId>(lower_type(*cast.type))
                                  : std::nullopt;
    }
    case ast::NodeKind::TypeName: {
      const auto& type_name = static_cast<const ast::TypeNameExpr&>(expr);
      if (type_name.type == nullptr) return std::nullopt;
      return lower_type(*type_name.type);
    }
    case ast::NodeKind::Unary: {
      const auto& unary = static_cast<const ast::UnaryExpr&>(expr);
      if (unary.op == UnaryOp::Negate && unary.operand != nullptr &&
          unary.operand->kind == ast::NodeKind::IntLiteral) {
        const auto& literal = static_cast<const ast::IntLiteral&>(*unary.operand);
        if (literal.suffix == IntSuffix::None) {
          if (literal.value <= 0x80000000ull) return types_.int_type();
          return types_.long_type();
        }
      }
      const auto operand = guess_expr_type(*unary.operand);
      if (!operand.has_value()) return std::nullopt;
      if (unary.op == UnaryOp::Deref) {
        return (types_.is_pointer(*operand) ||
                types_.kind(*operand) == TypeKind::Array)
                   ? std::optional<TypeId>(types_.info(*operand).element)
                   : std::nullopt;
      }
      if (unary.op == UnaryOp::AddressOf) return types_.pointer_to(*operand);
      if (unary.op == UnaryOp::LogicalNot) return types_.bool_type();
      return operand;
    }
    case ast::NodeKind::Binary: {
      const auto& binary = static_cast<const ast::BinaryExpr&>(expr);
      switch (binary.op) {
        case BinaryOp::LogicalOr:
        case BinaryOp::LogicalAnd:
        case BinaryOp::Less:
        case BinaryOp::LessEqual:
        case BinaryOp::Greater:
        case BinaryOp::GreaterEqual:
        case BinaryOp::Equal:
        case BinaryOp::NotEqual: return types_.bool_type();
        default: break;
      }
      if (const auto lhs = guess_expr_type(*binary.lhs); lhs.has_value()) return lhs;
      return guess_expr_type(*binary.rhs);
    }
    case ast::NodeKind::Conditional: {
      const auto& conditional = static_cast<const ast::ConditionalExpr&>(expr);
      if (const auto then_type = guess_expr_type(*conditional.then_expr);
          then_type.has_value()) {
        return then_type;
      }
      return guess_expr_type(*conditional.else_expr);
    }
    case ast::NodeKind::Is: return types_.bool_type();
    case ast::NodeKind::MatchExpr: {
      const auto& match_expr = static_cast<const ast::MatchExpr&>(expr);
      for (const ast::MatchArmAst& arm : match_expr.arms) {
        const ast::Expr* arm_value = match_arm_value_expr(arm);
        if (arm_value == nullptr) continue;
        if (const auto type = guess_expr_type(*arm_value); type.has_value()) return type;
      }
      return std::nullopt;
    }
    case ast::NodeKind::SizeofType:
    case ast::NodeKind::SizeofExpr: return types_.isize_type();
    case ast::NodeKind::ArrayLiteral: {
      const auto& array = static_cast<const ast::ArrayLiteralExpr&>(expr);
      if (!array.bracketed || array.elements.empty()) return std::nullopt;
      TypeId element{};
      std::uint64_t count = 0;
      const auto join = [&](TypeId type) -> bool {
        if (!types_.valid(type) || types_.is_error(type)) return false;
        if (!element.valid()) {
          element = type;
          return true;
        }
        if (element == type) return true;
        if (types_.const_compatible(element, type)) {
          element = types_.unqualified(element);
          return true;
        }
        if (types_.is_numeric(element) && types_.is_numeric(type)) {
          const TypeId merged = types_.common_numeric_type(element, type);
          if (!merged.valid()) return false;
          element = merged;
          return true;
        }
        return false;
      };
      for (const ast::Expr* item : array.elements) {
        if (item == nullptr) continue;
        if (item->kind == ast::NodeKind::NamedInit) return std::nullopt;
        if (item->kind == ast::NodeKind::RangePatternExpr) {
          const auto& range = static_cast<const ast::RangePatternExpr&>(*item);
          const auto first = eval_manifest(*range.begin);
          const auto last = eval_manifest(*range.end);
          if (!first.has_value() || !last.has_value() ||
              first->kind != ManifestConstant::Kind::Integer ||
              last->kind != ManifestConstant::Kind::Integer) {
            return std::nullopt;
          }
          const std::int64_t low = std::min(first->integer, last->integer);
          const std::int64_t high = std::max(first->integer, last->integer);
          if (range.inclusive && low > high) return std::nullopt;
          std::uint64_t span_count = 0;
          if (low <= high) {
            const std::uint64_t distance =
                static_cast<std::uint64_t>(high) - static_cast<std::uint64_t>(low);
            if (range.inclusive && distance == std::numeric_limits<std::uint64_t>::max()) {
              return std::nullopt;
            }
            span_count = range.inclusive ? distance + 1 : distance;
          }
          if (span_count > 1000000ull || count > 1000000ull - span_count) return std::nullopt;
          count += span_count;
          const bool fits_int = low >= std::numeric_limits<std::int32_t>::min() &&
                                high <= std::numeric_limits<std::int32_t>::max();
          if (!join(fits_int ? types_.int_type() : types_.long_type())) return std::nullopt;
          continue;
        }
        if (count >= 1000000ull) return std::nullopt;
        const auto guessed = guess_expr_type(*item);
        if (!guessed.has_value()) return std::nullopt;
        if (!join(*guessed)) return std::nullopt;
        ++count;
      }
      if (!element.valid() || count == 0) return std::nullopt;
      return types_.array_of(element, count);
    }
    case ast::NodeKind::Index: {
      const auto& index = static_cast<const ast::IndexExpr&>(expr);
      auto base = guess_expr_type(*index.base);
      if (!base.has_value()) return std::nullopt;
      if (index.extra_indices.empty() && is_string_type(types_.unqualified(*base))) {
        return types_.byte_type();
      }
      const std::size_t count = 1 + index.extra_indices.size();
      for (std::size_t i = 0; i < count; ++i) {
        if (!types_.is_pointer(*base) && !types_.is_dynamic_array(*base) &&
            types_.kind(*base) != TypeKind::Array && !types_.is_elements(*base)) {
          return std::nullopt;
        }
        base = types_.info(*base).element;
      }
      return base;
    }
    default: return std::nullopt;
  }
}

std::optional<FuncId> HirBuilder::select_constructor(
    TypeId type, const std::vector<ast::Expr*>& args,
    const std::vector<InternedString>& names, bool any_named, Span span) {
  const std::size_t argc = args.size();
  const auto found = ctor_lists_.find(type.value());
  if (found == ctor_lists_.end()) {
    error(span, DiagId::SemaArgumentCount,
          "no constructor of '" + std::string(types_.name(type)) + "' matches " +
              std::to_string(argc) + " argument(s)");
    return std::nullopt;
  }
  std::vector<FuncId> matches;
  std::string constraint_message;
  const auto accept = [&](FuncId id) {
    std::string unmet;
    if (!method_constraints_hold(id, &unmet)) {
      if (constraint_message.empty()) {
        constraint_message = unmet.empty() ? "requires an unsatisfied constraint" : unmet;
      }
      return;
    }
    matches.push_back(id);
  };
  for (FuncId id : found->second) {
    const hir::HirFunction& function = unit_.function(id);
    const std::size_t param_count =
        function.params.size() > 0 ? function.params.size() - 1 : 0;
    if (!any_named) {
      if (param_count == argc) accept(id);
      continue;
    }
    if (argc != param_count || names.size() != argc) continue;
    std::vector<bool> seen(param_count, false);
    bool ok = true;
    for (InternedString name : names) {
      if (!name.valid()) {
        ok = false;
        break;
      }
      const std::string_view text = interner_.view(name);
      std::optional<std::size_t> slot;
      for (std::size_t p = 0; p < param_count; ++p) {
        if (interner_.view(function.locals[function.params[p + 1].value()].name) ==
            text) {
          slot = p;
          break;
        }
      }
      if (!slot.has_value() || seen[*slot]) {
        ok = false;
        break;
      }
      seen[*slot] = true;
    }
    if (ok) accept(id);
  }
  if (matches.size() > 1 && !any_named) {
    const std::vector<CallArgumentInfo> arguments = classify_call_arguments(args);
    std::vector<std::pair<FuncId, std::vector<std::pair<int, int>>>> viable;
    for (FuncId id : matches) {
      if (auto quality = rank_candidate(id, 1, arguments); quality.has_value()) {
        viable.emplace_back(id, std::move(*quality));
      }
    }
    if (viable.size() == 1) return viable.front().first;
    if (!viable.empty()) {
      for (const auto& [id, quality] : viable) {
        bool best = true;
        for (const auto& [other_id, other_quality] : viable) {
          if (other_id.value() == id.value()) continue;
          if (!quality_dominates(quality, other_quality)) {
            best = false;
            break;
          }
        }
        if (best) return id;
      }
      error(span, DiagId::SemaAmbiguous,
            "constructor call for '" + std::string(types_.name(type)) +
                "' is ambiguous");
      return std::nullopt;
    }
    matches.clear();
  }
  if (matches.size() == 1) return matches.front();
  if (matches.empty()) {
    if (!constraint_message.empty()) {
      // Distinguish an unsatisfied `where` constraint from an arity mismatch.
      error(span, DiagId::SemaUnsupported,
            "constructor of '" + std::string(types_.name(type)) + "' " + constraint_message);
    } else {
      error(span, DiagId::SemaArgumentCount,
            "no constructor of '" + std::string(types_.name(type)) + "' matches " +
                std::to_string(argc) + " argument(s)");
    }
  } else {
    error(span, DiagId::SemaAmbiguous,
          "constructor call for '" + std::string(types_.name(type)) +
              "' is ambiguous");
  }
  return std::nullopt;
}

std::optional<TypeId> HirBuilder::statement_return_type(HirStmtId statement) {
  if (!statement.valid()) return std::nullopt;
  const hir::HirStmt& stmt = unit_.stmt(statement);
  return std::visit(
      [&](const auto& data) -> std::optional<TypeId> {
        using T = std::decay_t<decltype(data)>;
        if constexpr (std::is_same_v<T, hir::HirReturn>) {
          if (!data.value.valid()) return types_.void_type();
          return unit_.expr(data.value).type;
        } else if constexpr (std::is_same_v<T, hir::HirBlock> ||
                             std::is_same_v<T, hir::HirStmtGroup>) {
          for (HirStmtId inner : data.stmts) {
            if (auto found = statement_return_type(inner); found.has_value()) return found;
          }
          return std::nullopt;
        } else if constexpr (std::is_same_v<T, hir::HirIf>) {
          if (auto found = statement_return_type(data.then_branch); found.has_value()) {
            return found;
          }
          return statement_return_type(data.else_branch);
        } else if constexpr (std::is_same_v<T, hir::HirWhile> ||
                             std::is_same_v<T, hir::HirFor>) {
          return statement_return_type(data.body);
        } else if constexpr (std::is_same_v<T, hir::HirTry>) {
          if (auto found = statement_return_type(data.body); found.has_value()) return found;
          for (const hir::HirCatch& clause : data.catches) {
            if (auto found = statement_return_type(clause.body); found.has_value()) {
              return found;
            }
          }
          return std::nullopt;
        } else if constexpr (std::is_same_v<T, hir::HirPara>) {
          for (HirStmtId section : data.sections) {
            if (auto found = statement_return_type(section); found.has_value()) return found;
          }
          return std::nullopt;
        } else {
          return std::nullopt;
        }
      },
      stmt.data);
}
}  // namespace muc
