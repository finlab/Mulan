// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      pure recursive expression type inference (rules, memo, common type)
// not:       call/generic candidate queries (see infer_call.cpp, infer_generic.cpp)
// pass:      sema → hir
// concept:   expression type inference

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"
#include "hir/builder/infer_shared.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/string_interner.hpp"
#include "hir/hir_references.hpp"
#include "load/unit_loader.hpp"

namespace muc {

using namespace hir_detail;

using namespace infer_detail;

std::optional<TypeId> HirBuilder::infer_expr_type(const ast::Expr& expr, TypeId expected) {
  if (!types_.valid(expected) || types_.is_error(expected)) expected = TypeId{};
  InferQueryState state;
  return infer_expr_impl(expr, expected, state);
}

std::optional<TypeId> HirBuilder::infer_common_type(TypeId a, TypeId b) const {
  if (!types_.valid(a) || !types_.valid(b)) return std::nullopt;
  if (types_.is_error(a) || types_.is_error(b)) return std::nullopt;
  TypeId ua = types_.unqualified(a);
  TypeId ub = types_.unqualified(b);
  if (ua == ub) {
    if (types_.is_null(ua) && types_.is_null(ub)) return std::nullopt;
    if (types_.is_class(ua) || types_.is_interface_value(ua)) return ua;
    return ua;
  }
  if (types_.is_numeric(ua) && types_.is_numeric(ub)) {
    const TypeId common = types_.common_numeric_type(ua, ub);
    if (common.valid()) return types_.unqualified(common);
    return std::nullopt;
  }
  const auto common_with_null = [&](TypeId other) -> std::optional<TypeId> {
    const TypeId base = types_.unqualified(other);
    if (types_.is_pointer(base) || types_.is_function_pointer(base) ||
        types_.is_delegate(base) || types_.is_weak(base) ||
        types_.is_dynamic_array(base) || types_.is_class(base) ||
        types_.is_interface_value(base)) {
      return base;
    }
    return std::nullopt;
  };
  if (types_.is_null(ua)) return common_with_null(ub);
  if (types_.is_null(ub)) return common_with_null(ua);
  const auto interface_element = [&](TypeId type) {
    return types_.is_dynamic_interface(type) ? types_.info(type).element : type;
  };
  const auto convertible = [&](TypeId from, TypeId to) {
    if (from == to || types_.implicitly_convertible(from, to)) return true;
    if (!types_.is_dynamic_interface(to) && !types_.is_interface(to)) return false;
    const TypeId target = interface_element(to);
    if (types_.is_dynamic_interface(from) || types_.is_interface(from)) {
      const TypeId source = interface_element(from);
      if (source == target) return true;
      std::vector<TypeId> supers;
      collect_supers(source, supers);
      return std::find(supers.begin(), supers.end(), target) != supers.end();
    }
    return types_.is_class(from) && types_.is_interface(target) &&
           class_conforms(from, target);
  };
  const bool a_to_b = convertible(ua, ub);
  const bool b_to_a = convertible(ub, ua);
  if (a_to_b && !b_to_a) return ub;
  if (b_to_a && !a_to_b) return ua;
  if (a_to_b && b_to_a) return ua;
  return std::nullopt;
}

std::optional<TypeId> HirBuilder::infer_para_section_value_type(
    const ast::ParaSectionAst& section, TypeId expected) {
  if (section.value == nullptr) return std::nullopt;
  if (section.body == nullptr || section.body->stmts.empty()) {
    return infer_expr_type(*section.value, expected);
  }
  const auto saved_overlay = infer_local_types_;
  const auto declare = [&](InternedString name, TypeId type) {
    if (!name.valid() || !types_.valid(type) || types_.is_error(type) ||
        types_.is_void(type)) {
      return;
    }
    infer_local_types_[name] = types_.unqualified(type);
  };
  for (const ast::Stmt* stmt : section.body->stmts) {
    if (stmt == nullptr || stmt->kind != ast::NodeKind::DeclStmt) continue;
    const auto& decl = static_cast<const ast::DeclStmt&>(*stmt);
    TypeId decl_type{};
    if (decl.is_auto) {
      if (decl.init != nullptr) {
        if (const auto type = infer_expr_type(*decl.init); type.has_value()) {
          decl_type = *type;
        }
      }
    } else if (decl.type != nullptr) {
      decl_type = lower_type(*decl.type);
    }
    declare(decl.name, decl_type);
    for (const auto& [extra_name, extra_init] : decl.extra_declarators) {
      TypeId extra_type = decl_type;
      if (decl.is_auto && extra_init != nullptr) {
        if (const auto type = infer_expr_type(*extra_init); type.has_value()) {
          extra_type = *type;
        } else {
          extra_type = TypeId{};
        }
      }
      declare(extra_name, extra_type);
    }
  }
  const auto result = infer_expr_type(*section.value, expected);
  infer_local_types_ = saved_overlay;
  return result;
}

TypeId HirBuilder::infer_callee_result_type(FuncId function) const {
  const hir::HirFunction& fn = unit_.function(function);
  if (fn.returns_ref && types_.is_pointer(fn.return_type)) {
    return types_.info(fn.return_type).element;
  }
  return fn.return_type;
}

std::optional<TypeId> HirBuilder::infer_expr_impl(const ast::Expr& expr, TypeId expected,
                                                  InferQueryState& state) {
  if (!types_.valid(expected) || types_.is_error(expected)) expected = TypeId{};
  if (state.depth >= max_nesting_) return std::nullopt;
  const InferQueryState::Key key{&expr, expected};
  if (const auto found = state.memo.find(key); found != state.memo.end()) {
    return found->second;
  }
  struct DepthGuard {
    InferQueryState& state;
    explicit DepthGuard(InferQueryState& s) : state(s) { ++state.depth; }
    ~DepthGuard() { --state.depth; }
  } depth_guard{state};
  const auto done = [&](std::optional<TypeId> result) -> std::optional<TypeId> {
    state.memo.emplace(key, result);
    return result;
  };
  // Infer an expression in a block arm/branch whose prefix may declare locals; those
  // locals are visible to the tail expression but not to the enclosing function.
  const auto infer_tail_in_block = [&](const ast::BlockStmt* block, const ast::Expr& tail,
                                       TypeId tail_expected) -> std::optional<TypeId> {
    if (block == nullptr || block->stmts.size() <= 1) {
      return infer_expr_impl(tail, tail_expected, state);
    }
    const auto saved_overlay = infer_local_types_;
    const auto declare = [&](InternedString name, TypeId type) {
      if (!name.valid() || !types_.valid(type) || types_.is_error(type) ||
          types_.is_void(type)) {
        return;
      }
      infer_local_types_[name] = types_.unqualified(type);
    };
    for (std::size_t i = 0; i + 1 < block->stmts.size(); ++i) {
      const ast::Stmt* stmt = block->stmts[i];
      if (stmt == nullptr || stmt->kind != ast::NodeKind::DeclStmt) continue;
      const auto& decl = static_cast<const ast::DeclStmt&>(*stmt);
      TypeId decl_type{};
      if (decl.is_auto) {
        if (decl.init != nullptr) {
          if (const auto type = infer_expr_impl(*decl.init, TypeId{}, state);
              type.has_value()) {
            decl_type = *type;
          }
        }
      } else if (decl.type != nullptr) {
        decl_type = lower_type(*decl.type);
      }
      declare(decl.name, decl_type);
      for (const auto& [extra_name, extra_init] : decl.extra_declarators) {
        TypeId extra_type = decl_type;
        if (decl.is_auto && extra_init != nullptr) {
          if (const auto type = infer_expr_impl(*extra_init, TypeId{}, state);
              type.has_value()) {
            extra_type = *type;
          } else {
            extra_type = TypeId{};
          }
        }
        declare(extra_name, extra_type);
      }
    }
    const auto result = infer_expr_impl(tail, tail_expected, state);
    infer_local_types_ = saved_overlay;
    return result;
  };

  switch (expr.kind) {
    case ast::NodeKind::IntLiteral: {
      const auto& literal = static_cast<const ast::IntLiteral&>(expr);
      switch (literal.suffix) {
        case IntSuffix::U: return done(types_.uint_type());
        case IntSuffix::L: return done(types_.long_type());
        case IntSuffix::UL: return done(types_.ulong_type());
        default: break;
      }
      if (expected.valid() && unsuffixed_literal_fits(types_, expected, literal.value, false)) {
        return done(types_.unqualified(expected));
      }
      return done(natural_int_literal_type(types_, literal.value, false));
    }
    case ast::NodeKind::FloatLiteral:
      return done(static_cast<const ast::FloatLiteral&>(expr).is_float32
                      ? types_.float_type()
                      : types_.double_type());
    case ast::NodeKind::BoolLiteral: return done(types_.bool_type());
    case ast::NodeKind::CharLiteral: return done(types_.char_type());
    case ast::NodeKind::StringLiteral: {
      const auto& literal = static_cast<const ast::StringLiteral&>(expr);
      if (literal.prefix == StringPrefix::C) {
        return done(types_.pointer_to(types_.const_type(types_.char_type())));
      }
      return done(string_type_);
    }
    case ast::NodeKind::FString: return done(string_type_);
    case ast::NodeKind::NullLiteral: return done(types_.null_type());
    case ast::NodeKind::Paren: {
      const auto& inner = static_cast<const ast::ParenExpr&>(expr);
      if (inner.inner == nullptr) return done(std::nullopt);
      return done(infer_expr_impl(*inner.inner, expected, state));
    }
    case ast::NodeKind::This:
      if (!current_this_.valid() || !current_method_owner_.valid()) return done(std::nullopt);
      return done(current_method_owner_);
    case ast::NodeKind::Identifier: {
      const auto& identifier = static_cast<const ast::IdentifierExpr&>(expr);
      if (!infer_local_types_.empty()) {
        if (const auto overlay = infer_local_types_.find(identifier.name);
            overlay != infer_local_types_.end()) {
          return done(overlay->second);
        }
      }
      if (const auto local = find_local(identifier.name); local.has_value()) {
        const hir::HirLocal& info = current_->locals[local->value()];
        if (local != current_this_ && info.is_ref && types_.is_pointer(info.type)) {
          return done(types_.unqualified(types_.info(info.type).element));
        }
        return done(info.type);
      }
      if (const auto external = find_extern_var(identifier.name, expr.span, false);
          external.has_value()) {
        return done(external->type);
      }
      if (const auto builtin = comptime_constant(identifier.name); builtin.has_value()) {
        return done(builtin->type);
      }
      if (const auto manifest = find_manifest(identifier.name, expr.span, false);
          manifest.has_value()) {
        return done(manifest->type);
      }
      if (current_this_.valid() &&
          (types_.is_struct(current_method_owner_) ||
           types_.is_class(current_method_owner_))) {
        for (const StructField& field : types_.info(current_method_owner_).fields) {
          if (field.name == interner_.view(identifier.name)) return done(field.type);
        }
      }
      return done(std::nullopt);
    }
    case ast::NodeKind::Unary: {
      const auto& unary = static_cast<const ast::UnaryExpr&>(expr);
      if (unary.operand == nullptr) return done(std::nullopt);
      if (unary.op == UnaryOp::LogicalNot) {
        return done(types_.bool_type());
      }
      if (unary.op == UnaryOp::Move) {
        return done(infer_expr_impl(*unary.operand, TypeId{}, state));
      }
      if (unary.op == UnaryOp::Deref) {
        const auto operand = infer_expr_impl(*unary.operand, TypeId{}, state);
        if (!operand.has_value()) return done(std::nullopt);
        if (types_.is_pointer(*operand) || types_.kind(*operand) == TypeKind::Array) {
          return done(types_.info(*operand).element);
        }
        return done(std::nullopt);
      }
      if (unary.op == UnaryOp::AddressOf) {
        const auto operand = infer_expr_impl(*unary.operand, TypeId{}, state);
        if (!operand.has_value()) return done(std::nullopt);
        return done(types_.pointer_to(*operand));
      }
      if (unary.op == UnaryOp::Negate) {
        std::uint64_t magnitude = 0;
        bool negative = false;
        if (unsuffixed_int_literal(unary.operand, magnitude, negative) && !negative) {
          if (expected.valid() &&
              unsuffixed_literal_fits(types_, expected, magnitude, true)) {
            return done(types_.unqualified(expected));
          }
          return done(natural_int_literal_type(types_, magnitude, true));
        }
      }
      const auto operand = infer_expr_impl(*unary.operand, TypeId{}, state);
      if (!operand.has_value()) return done(std::nullopt);
      TypeId base = types_.unqualified(*operand);
      if ((types_.is_struct(base) || types_.is_class(base)) &&
          operator_types_.contains(base.value())) {
        const char* symbol = unary.op == UnaryOp::Negate    ? "-"
                             : unary.op == UnaryOp::Positive ? "+"
                             : unary.op == UnaryOp::BitNot   ? "~"
                                                             : nullptr;
        if (symbol == nullptr) return done(std::nullopt);
        const std::vector<FuncId> found =
            matching_operators(base, interner_.intern(symbol), TypeId{}, false);
        if (found.size() == 1) return done(infer_callee_result_type(found.front()));
        if (!found.empty()) {
          const TypeId first = infer_callee_result_type(found.front());
          for (FuncId id : found) {
            if (!type_id_equal_unqualified(types_, infer_callee_result_type(id), first)) {
              return done(std::nullopt);
            }
          }
          return done(first);
        }
        return done(std::nullopt);
      }
      if (unary.op == UnaryOp::BitNot) {
        return done(types_.is_integer(base) ? base : std::optional<TypeId>{});
      }
      if (types_.is_numeric(base)) return done(base);
      return done(std::nullopt);
    }
    case ast::NodeKind::Binary: {
      const auto& binary = static_cast<const ast::BinaryExpr&>(expr);
      if (binary.lhs == nullptr || binary.rhs == nullptr) return done(std::nullopt);
      if (binary.op == BinaryOp::LogicalOr || binary.op == BinaryOp::LogicalAnd ||
          is_comparison(binary.op)) {
        return done(types_.bool_type());
      }
      const auto lhs = infer_expr_impl(*binary.lhs, TypeId{}, state);
      const auto rhs = infer_expr_impl(*binary.rhs, TypeId{}, state);
      if (!lhs.has_value() || !rhs.has_value()) return done(std::nullopt);
      TypeId lhs_type = types_.unqualified(*lhs);
      TypeId rhs_type = types_.unqualified(*rhs);
      const char* symbol = binary_symbol(binary.op);
      if (symbol != nullptr && (types_.is_struct(lhs_type) || types_.is_class(lhs_type) ||
                                types_.is_struct(rhs_type) || types_.is_class(rhs_type))) {
        const InternedString op_symbol = interner_.intern(symbol);
        const auto try_operator = [&](TypeId owner, bool member) -> std::optional<TypeId> {
          if (!types_.is_struct(owner) && !types_.is_class(owner)) return std::nullopt;
          std::vector<FuncId> found =
              member ? matching_operators(owner, op_symbol, rhs_type, true)
                     : matching_static_operators(owner, op_symbol, lhs_type, rhs_type);
          if (found.empty()) return std::nullopt;
          const TypeId first = infer_callee_result_type(found.front());
          for (FuncId id : found) {
            if (!type_id_equal_unqualified(types_, infer_callee_result_type(id), first)) {
              return std::nullopt;
            }
          }
          return first;
        };
        if (auto result = try_operator(lhs_type, true); result.has_value()) {
          return done(result);
        }
        if (auto result = try_operator(lhs_type, false); result.has_value()) {
          return done(result);
        }
        if (auto result = try_operator(rhs_type, true); result.has_value()) {
          return done(result);
        }
        if (auto result = try_operator(rhs_type, false); result.has_value()) {
          return done(result);
        }
        if ((types_.is_struct(lhs_type) || types_.is_class(lhs_type) ||
             types_.is_struct(rhs_type) || types_.is_class(rhs_type))) {
          if (binary.op == BinaryOp::Equal || binary.op == BinaryOp::NotEqual) {
            if (types_.is_class(lhs_type) && types_.is_class(rhs_type)) {
              return done(types_.bool_type());
            }
            if (types_.is_interface_value(lhs_type) || types_.is_interface_value(rhs_type) ||
                types_.is_dynamic_array(lhs_type) || types_.is_dynamic_array(rhs_type)) {
              return done(types_.bool_type());
            }
          }
          return done(std::nullopt);
        }
      }
      if (binary.op == BinaryOp::Subtract && types_.is_pointer(lhs_type) &&
          types_.is_pointer(rhs_type)) {
        return done(types_.isize_type());
      }
      if ((binary.op == BinaryOp::Add || binary.op == BinaryOp::Subtract) &&
          types_.is_pointer(lhs_type) && types_.is_integer(rhs_type)) {
        return done(lhs_type);
      }
      if (binary.op == BinaryOp::Add && types_.is_integer(lhs_type) &&
          types_.is_pointer(rhs_type)) {
        return done(rhs_type);
      }
      const auto retype_literal = [&](const ast::Expr* operand, TypeId& type,
                                      TypeId target) {
        std::uint64_t magnitude = 0;
        bool negative = false;
        if (!unsuffixed_int_literal(operand, magnitude, negative)) return;
        if (!types_.is_integer(target)) return;
        if (!types_.is_integer(type) && !types_.is_enum(type)) return;
        if (types_.common_numeric_type(type, target).valid()) return;
        if (unsuffixed_literal_fits(types_, target, magnitude, negative)) {
          type = types_.unqualified(target);
        }
      };
      retype_literal(binary.lhs, lhs_type, rhs_type);
      retype_literal(binary.rhs, rhs_type, lhs_type);
      if (lhs_type != rhs_type) {
        if (types_.is_numeric(lhs_type) && types_.is_numeric(rhs_type)) {
          const TypeId join = types_.common_numeric_type(lhs_type, rhs_type);
          if (join.valid()) {
            lhs_type = types_.unqualified(join);
            rhs_type = lhs_type;
          } else {
            return done(std::nullopt);
          }
        } else if (types_.implicitly_convertible(rhs_type, lhs_type)) {
          rhs_type = lhs_type;
        } else if (types_.implicitly_convertible(lhs_type, rhs_type)) {
          lhs_type = rhs_type;
        } else {
          return done(std::nullopt);
        }
      }
      if (is_arithmetic(binary.op)) {
        if (types_.is_numeric(lhs_type)) return done(lhs_type);
        return done(std::nullopt);
      }
      if (is_bitwise_or_shift(binary.op)) {
        if (types_.is_integer(lhs_type)) return done(lhs_type);
        return done(std::nullopt);
      }
      return done(std::nullopt);
    }
    case ast::NodeKind::IfExpr: {
      const auto& if_expr = static_cast<const ast::IfExpr&>(expr);
      std::optional<TypeId> result;
      bool invalid = false;
      const auto add_type = [&](std::optional<TypeId> branch_type) {
        if (invalid || !branch_type.has_value()) return;
        if (types_.is_void(*branch_type) || types_.is_error(*branch_type)) {
          invalid = true;
          return;
        }
        if (!result.has_value()) {
          result = *branch_type;
          return;
        }
        const auto joined = infer_common_type(*result, *branch_type);
        if (!joined.has_value()) {
          invalid = true;
          return;
        }
        result = *joined;
      };
      // Binding forms (`v is Alt(x)` / `o is C c`) make the bound payload/narrowed view
      // visible to the then branch only, including when that branch's type is inferred.
      const auto add_condition_bindings = [&](const ast::Expr* condition) {
        if (condition == nullptr || condition->kind != ast::NodeKind::Is) return;
        const auto& is_cond = static_cast<const ast::IsExpr&>(*condition);
        if (is_cond.bindings.empty() || is_cond.value == nullptr ||
            is_cond.type == nullptr) {
          return;
        }
        const auto from_type = infer_expr_impl(*is_cond.value, TypeId{}, state);
        if (!from_type.has_value() || !types_.valid(*from_type) ||
            types_.is_error(*from_type)) {
          return;
        }
        const TypeId from = *from_type;
        if (types_.is_variant(from)) {
          if (is_cond.type->kind != ast::NodeKind::NamedType) return;
          const auto& named = static_cast<const ast::NamedType&>(*is_cond.type);
          const std::string_view name = interner_.view(named.name);
          const TypeInfo& info = types_.info(from);
          for (const VariantAlt& alt : info.alternatives) {
            if (alt.name != name) continue;
            for (std::size_t b = 0;
                 b < is_cond.bindings.size() && b < alt.payload.size(); ++b) {
              if (!is_cond.bindings[b].valid()) continue;
              if (interner_.view(is_cond.bindings[b]) == "_") continue;
              infer_local_types_[is_cond.bindings[b]] =
                  types_.unqualified(alt.payload[b]);
            }
            return;
          }
          return;
        }
        const TypeId target = lower_type(*is_cond.type);
        const TypeId target_base = types_.unqualified(target);
        const TypeId target_interface =
            types_.is_dynamic_interface(target_base)
                ? types_.info(target_base).element
                : target_base;
        const bool class_to_class =
            types_.is_class(types_.unqualified(from)) &&
            types_.is_class(target_base);
        if ((types_.is_interface_value(from) || class_to_class) &&
            (types_.is_class(target_base) ||
             types_.is_interface(target_interface))) {
          if (!is_cond.bindings.empty() && is_cond.bindings.front().valid() &&
              interner_.view(is_cond.bindings.front()) != "_") {
            infer_local_types_[is_cond.bindings.front()] = target_base;
          }
        }
      };
      const auto infer_block_branch = [&](const ast::BlockStmt* block,
                                          bool apply_bindings) {
        if (block == nullptr) return;
        if (ast_block_diverges(*block, false)) return;
        const ast::Expr* tail = block_value_expr(*block);
        if (tail == nullptr || ast_expr_diverges(*tail)) return;
        if (!apply_bindings) {
          add_type(infer_tail_in_block(block, *tail, expected));
          return;
        }
        const auto saved_overlay = infer_local_types_;
        add_condition_bindings(if_expr.condition);
        add_type(infer_tail_in_block(block, *tail, expected));
        infer_local_types_ = saved_overlay;
      };
      if (if_expr.then_branch == nullptr) return done(std::nullopt);
      infer_block_branch(if_expr.then_branch, true);
      if (if_expr.else_if != nullptr) {
        if (!ast_expr_diverges(*if_expr.else_if)) {
          add_type(infer_expr_impl(*if_expr.else_if, expected, state));
        }
      } else if (if_expr.else_branch != nullptr) {
        infer_block_branch(if_expr.else_branch, false);
      } else {
        return done(std::nullopt);
      }
      if (invalid) return done(std::nullopt);
      return done(result);
    }
    case ast::NodeKind::MatchExpr: {
      const auto& match_expr = static_cast<const ast::MatchExpr&>(expr);
      std::optional<TypeId> result;
      for (const ast::MatchArmAst& arm : match_expr.arms) {
        const ast::Stmt* body = match_arm_body_stmt(arm);
        if (body != nullptr && ast_stmt_diverges(*body, false)) continue;
        const ast::Expr* arm_value = match_arm_value_expr(arm);
        if (arm_value == nullptr || ast_expr_diverges(*arm_value)) return done(std::nullopt);
        const auto arm_type =
            arm.body != nullptr
                ? infer_tail_in_block(arm.body, *arm_value, expected)
                : infer_expr_impl(*arm_value, expected, state);
        if (!arm_type.has_value() || types_.is_void(*arm_type) ||
            types_.is_error(*arm_type)) {
          return done(std::nullopt);
        }
        if (!result.has_value()) {
          result = *arm_type;
        } else {
          const auto joined = infer_common_type(*result, *arm_type);
          if (!joined.has_value()) return done(std::nullopt);
          result = *joined;
        }
      }
      return done(result);
    }
    case ast::NodeKind::Is: return done(types_.bool_type());
    case ast::NodeKind::Cast: {
      const auto& cast = static_cast<const ast::CastExpr&>(expr);
      if (cast.type == nullptr) return done(std::nullopt);
      return done(lower_type(*cast.type));
    }
    case ast::NodeKind::TypeName: {
      const auto& type_name = static_cast<const ast::TypeNameExpr&>(expr);
      if (type_name.type == nullptr) return done(std::nullopt);
      return done(lower_type(*type_name.type));
    }
    case ast::NodeKind::Question: {
      const auto& question = static_cast<const ast::QuestionExpr&>(expr);
      if (question.value == nullptr || current_ == nullptr) return done(std::nullopt);
      const auto source = infer_expr_impl(*question.value, TypeId{}, state);
      if (!source.has_value()) return done(std::nullopt);
      const TypeId source_base = types_.unqualified(*source);
      if (const auto some = variant_alt(source_base, "Some"); some.has_value()) {
        const TypeInfo& info = types_.info(source_base);
        if (*some < info.alternatives.size() &&
            !info.alternatives[*some].payload.empty()) {
          return done(info.alternatives[*some].payload.front());
        }
      }
      if (const auto ok = variant_alt(source_base, "Ok"); ok.has_value()) {
        const TypeInfo& info = types_.info(source_base);
        if (*ok < info.alternatives.size() && !info.alternatives[*ok].payload.empty()) {
          return done(info.alternatives[*ok].payload.front());
        }
      }
      return done(std::nullopt);
    }
    case ast::NodeKind::SizeofType:
    case ast::NodeKind::SizeofExpr:
    case ast::NodeKind::Offsetof: return done(types_.isize_type());
    case ast::NodeKind::TypeofType:
    case ast::NodeKind::TypeofExpr: return done(types_.type_info_type());
    case ast::NodeKind::ArrayLiteral: {
      const auto& array = static_cast<const ast::ArrayLiteralExpr&>(expr);
      if (!array.bracketed) return done(std::nullopt);
      const TypeId expected_base =
          expected.valid() ? types_.unqualified(expected) : TypeId{};
      const bool expected_array_like =
          expected_base.valid() &&
          (types_.kind(expected_base) == TypeKind::Array ||
           types_.is_dynamic_array(expected_base) || types_.is_elements(expected_base));
      const TypeId expected_element =
          expected_array_like ? types_.info(expected_base).element : TypeId{};
      if (array.elements.empty()) {
        if (expected_array_like) {
          // A static target needs its exact length here; a shorter non-empty literal is
          // default-filled at build time, not treated as the target array type.
          if (types_.kind(expected_base) == TypeKind::Array) return done(std::nullopt);
          return done(expected_base);
        }
        return done(std::nullopt);
      }
      TypeId element{};
      std::uint64_t count = 0;
      const auto element_matches_expected = [&](TypeId actual) -> bool {
        if (!expected_element.valid()) return true;
        if (!types_.valid(actual)) return false;
        if (type_id_equal_unqualified(types_, actual, expected_element)) return true;
        if (types_.implicitly_convertible(actual, expected_element)) return true;
        return false;
      };
      const auto join = [&](TypeId type, bool from_range) -> bool {
        if (!types_.valid(type) || types_.is_error(type)) return false;
        if (!element.valid()) {
          element = type;
          return true;
        }
        if (expected_array_like && from_range) return true;
        const auto joined = infer_common_type(element, type);
        if (!joined.has_value()) return false;
        element = *joined;
        return true;
      };
      for (const ast::Expr* item : array.elements) {
        if (item == nullptr) continue;
        if (item->kind == ast::NodeKind::NamedInit) return done(std::nullopt);
        if (item->kind == ast::NodeKind::RangePatternExpr) {
          const auto& range = static_cast<const ast::RangePatternExpr&>(*item);
          const auto first = eval_manifest(*range.begin);
          const auto last = eval_manifest(*range.end);
          if (!first.has_value() || !last.has_value() ||
              first->kind != ManifestConstant::Kind::Integer ||
              last->kind != ManifestConstant::Kind::Integer) {
            return done(std::nullopt);
          }
          const std::int64_t low = std::min(first->integer, last->integer);
          const std::int64_t high = std::max(first->integer, last->integer);
          if (range.inclusive && low > high) return done(std::nullopt);
          std::uint64_t span_count = 0;
          if (low <= high) {
            const std::uint64_t distance =
                static_cast<std::uint64_t>(high) - static_cast<std::uint64_t>(low);
            if (range.inclusive &&
                distance == std::numeric_limits<std::uint64_t>::max()) {
              return done(std::nullopt);
            }
            span_count = range.inclusive ? distance + 1 : distance;
          }
          if (span_count > 1000000ull || count > 1000000ull - span_count) {
            return done(std::nullopt);
          }
          count += span_count;
          const bool fits_int = low >= std::numeric_limits<std::int32_t>::min() &&
                                high <= std::numeric_limits<std::int32_t>::max();
          if (!join(fits_int ? types_.int_type() : types_.long_type(), true)) {
            return done(std::nullopt);
          }
          continue;
        }
        if (count >= 1000000ull) return done(std::nullopt);
        const auto guessed = infer_expr_impl(*item, expected_element, state);
        if (!guessed.has_value()) return done(std::nullopt);
        if (expected_array_like) {
          if (!element_matches_expected(*guessed)) return done(std::nullopt);
          if (!element.valid()) element = expected_element;
        }
        if (!join(*guessed, false)) return done(std::nullopt);
        ++count;
      }
      if (count == 0) {
        if (expected_array_like) return done(expected_base);
        return done(std::nullopt);
      }
      if (expected_array_like) {
        if (types_.kind(expected_base) == TypeKind::Array) {
          const std::uint32_t expected_length = types_.info(expected_base).length;
          if (expected_length == count) return done(expected_base);
          if (expected_length > count && element.valid()) {
            // Fewer elements than the target static array: report the literal's own array
            // type so overload ranking does not treat it as an exact target match.
            return done(types_.array_of(types_.unqualified(element), count));
          }
          return done(std::nullopt);
        }
        return done(expected_base);
      }
      if (!element.valid()) return done(std::nullopt);
      return done(types_.array_of(element, count));
    }
    case ast::NodeKind::Index: {
      const auto& index = static_cast<const ast::IndexExpr&>(expr);
      if (index.base == nullptr) return done(std::nullopt);
      const auto base = infer_expr_impl(*index.base, TypeId{}, state);
      if (!base.has_value()) return done(std::nullopt);
      TypeId current = types_.unqualified(*base);
      if (index.extra_indices.empty() && is_string_type(current)) {
        return done(types_.byte_type());
      }
      const std::size_t count = 1 + index.extra_indices.size();
      bool container = types_.is_pointer(current) || types_.is_dynamic_array(current) ||
                       types_.kind(current) == TypeKind::Array ||
                       types_.is_elements(current);
      if (container) {
        for (std::size_t i = 0; i < count; ++i) {
          if (!types_.is_pointer(current) && !types_.is_dynamic_array(current) &&
              types_.kind(current) != TypeKind::Array && !types_.is_elements(current)) {
            return done(std::nullopt);
          }
          current = types_.unqualified(types_.info(current).element);
        }
        return done(current);
      }
      if (types_.is_struct(current) || types_.is_class(current)) {
        const std::vector<TypeId> index_types(count, types_.isize_type());
        std::vector<FuncId> found =
            matching_operators_multi(current, interner_.intern("[]"), index_types);
        if (found.empty()) return done(std::nullopt);
        if (found.size() > 1) {
          const bool receiver_const = guess_place_is_const(*index.base);
          std::vector<FuncId> filtered;
          for (FuncId id : found) {
            if (unit_.function(id).is_const_method == receiver_const) {
              filtered.push_back(id);
            }
          }
          if (!filtered.empty()) found = std::move(filtered);
        }
        if (found.size() == 1) return done(infer_callee_result_type(found.front()));
        const TypeId first = infer_callee_result_type(found.front());
        for (FuncId id : found) {
          if (!type_id_equal_unqualified(types_, infer_callee_result_type(id), first)) {
            return done(std::nullopt);
          }
        }
        return done(first);
      }
      return done(std::nullopt);
    }
    case ast::NodeKind::Field: {
      const auto& field = static_cast<const ast::FieldExpr&>(expr);
      if (field.base == nullptr) return done(std::nullopt);
      auto base = infer_expr_impl(*field.base, TypeId{}, state);
      if (!base.has_value() && field.base->kind == ast::NodeKind::Identifier) {
        const auto& identifier = static_cast<const ast::IdentifierExpr&>(*field.base);
        if (const auto type = peek_type(interner_.view(identifier.name)); type.has_value() &&
            types_.is_enum(*type)) {
          return done(*type);
        }
      }
      if (!base.has_value()) return done(std::nullopt);
      if (types_.is_variant(*base) &&
          variant_alt(*base, interner_.view(field.field)).has_value()) {
        return done(*base);
      }
      TypeId base_type = *base;
      if (types_.is_pointer(types_.unqualified(base_type))) {
        base_type = types_.info(types_.unqualified(base_type)).element;
      }
      const TypeKind kind = types_.kind(types_.unqualified(base_type));
      if (kind != TypeKind::Struct && kind != TypeKind::Class && kind != TypeKind::Union) {
        return done(std::nullopt);
      }
      const TypeId base_unqualified = types_.unqualified(base_type);
      for (const StructField& candidate : types_.info(base_unqualified).fields) {
        if (candidate.name == interner_.view(field.field)) return done(candidate.type);
      }
      if (const auto promoted = find_promoted_field(base_unqualified,
                                                    interner_.view(field.field));
          promoted.has_value()) {
        return done(promoted->type);
      }
      if (const auto promote = find_promote_member(base_unqualified,
                                                   interner_.view(field.field));
          !is_this_expr(field.base) && promote.has_value() && promote->is_field &&
          promoted_member_visible(*promote) &&
          !container_has_member(base_unqualified, interner_.view(field.field))) {
        const TypeInfo& source = types_.info(types_.unqualified(promote->source_type));
        if (promote->source_field_index < source.fields.size()) {
          return done(source.fields[promote->source_field_index].type);
        }
      }
      return done(std::nullopt);
    }
    case ast::NodeKind::Call: {
      return done(infer_call_impl(static_cast<const ast::CallExpr&>(expr), expected, state));
    }
    case ast::NodeKind::LambdaExpr: {
      if (!expected.valid()) return done(std::nullopt);
      const TypeId base = types_.unqualified(expected);
      if (types_.is_function_pointer(base) || types_.is_delegate(base)) {
        return done(expected);
      }
      return done(std::nullopt);
    }
    case ast::NodeKind::New: {
      const auto& new_expr = static_cast<const ast::NewExpr&>(expr);
      if (new_expr.type == nullptr) return done(std::nullopt);
      if (new_expr.array_lengths.empty() &&
          new_expr.type->kind == ast::NodeKind::NamedType) {
        const auto& named = static_cast<const ast::NamedType&>(*new_expr.type);
        const std::string generic_name(interner_.view(named.name));
        const std::vector<GenericDecl> candidates =
            preferred_generic_classes(generic_name);
        if (!candidates.empty() && candidates.front().declaration != nullptr &&
            candidates.front().declaration->is_class) {
          const ast::StructDecl& declaration = *candidates.front().declaration;
          bool has_value_param = false;
          for (std::size_t i = 0; i < declaration.type_params.size(); ++i) {
            if (i < declaration.value_params.size() && declaration.value_params[i]) {
              has_value_param = true;
            }
          }
          if (!has_value_param) {
            const auto inferred = infer_generic_construction_types(
                declaration, new_expr.args, expr.span, false);
            if (inferred.has_value()) {
              const GenericDecl& selected =
                  select_generic_class(candidates, *inferred, {}, expr.span);
              const TypeId instance =
                  instantiate_generic_class(selected, *inferred, {}, expr.span);
              if (types_.valid(instance) && !types_.is_error(instance)) {
                return done(instance);
              }
            }
          }
          if (expected.valid() && !types_.is_error(expected)) {
            const TypeId target = types_.unqualified(expected);
            if (const auto instance = generic_instance_args_.find(target.value());
                instance != generic_instance_args_.end() &&
                instance->second.name == generic_name) {
              return done(target);
            }
          }
          return done(std::nullopt);
        }
      }
      if (new_expr.array_lengths.empty()) {
        return done(lower_type(*new_expr.type));
      }
      if (new_expr.array_lengths.size() == 1) {
        const TypeId element = lower_type(*new_expr.type);
        if (!types_.valid(element) || types_.is_error(element)) return done(std::nullopt);
        return done(types_.dynamic_array_of(element));
      }
      return done(std::nullopt);
    }
    default: return done(std::nullopt);
  }
}

}  // namespace muc
