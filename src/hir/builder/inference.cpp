// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      builder-local inference variables, unification, and HIR type substitution
// not:       generic declaration instantiation (see generic*.cpp) or lambda lowering
// pass:      sema → hir
// concept:   inference variables

#include "hir/builder/inference.hpp"

#include <algorithm>
#include <functional>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>

#include "hir/hir_builder.hpp"

namespace muc {

TypeId InferenceContext::add_var(InternedString param, std::string display, Span span) {
  const TypeId id = types_.infer_var(std::move(display));
  by_id_.emplace(id.value(), vars_.size());
  vars_.push_back({id, param, span, std::nullopt, InferenceOrigin::Argument, {}, {},
                   InferenceOrigin::Argument, {}});
  return id;
}

InferenceVar* InferenceContext::find(TypeId id) {
  const TypeId base = types_.unqualified(id);
  const auto found = by_id_.find(base.value());
  return found == by_id_.end() ? nullptr : &vars_[found->second];
}

const InferenceVar* InferenceContext::find(TypeId id) const {
  const TypeId base = types_.unqualified(id);
  const auto found = by_id_.find(base.value());
  return found == by_id_.end() ? nullptr : &vars_[found->second];
}

bool InferenceContext::owns(TypeId id) const { return find(id) != nullptr; }

TypeId InferenceContext::resolve(TypeId id) const {
  TypeId current = types_.unqualified(id);
  for (int guard = 0; guard < 64; ++guard) {
    const InferenceVar* var = find(current);
    if (var == nullptr || !var->binding.has_value()) return current;
    const TypeId next = types_.unqualified(*var->binding);
    if (next == current) return current;
    current = next;
  }
  return current;
}

std::optional<TypeId> InferenceContext::resolve_bound(TypeId id) const {
  const TypeId resolved = resolve(id);
  if (find(resolved) != nullptr) return std::nullopt;
  return resolved;
}

TypeId InferenceContext::resolve_substitution(TypeId id, bool include_tentative) const {
  TypeId current = types_.unqualified(id);
  for (int guard = 0; guard < 64; ++guard) {
    const InferenceVar* var = find(current);
    if (var == nullptr || !var->binding.has_value()) return current;
    const TypeId next = types_.unqualified(*var->binding);
    if (types_.is_infer(next) && owns(next)) {
      if (next == current) return current;
      current = next;
      continue;
    }
    if (!include_tentative && var->origin > InferenceOrigin::Argument) return current;
    return next;
  }
  return current;
}

bool InferenceContext::bind(TypeId var_id, TypeId value, InferenceOrigin origin, Span span) {
  TypeId target = types_.unqualified(var_id);
  // Follow equality links to the representative variable that owns the effective binding.
  for (int guard = 0; guard < 64; ++guard) {
    InferenceVar* current = find(target);
    if (current == nullptr) return false;
    if (!current->binding.has_value()) break;
    const TypeId next = types_.unqualified(*current->binding);
    if (types_.is_infer(next) && owns(next) && next != target) {
      target = next;
      continue;
    }
    break;
  }
  InferenceVar* var = find(target);
  if (var == nullptr) return false;
  const TypeId incoming = resolve(value);
  if (!var->binding.has_value()) {
    var->binding = incoming;
    var->origin = origin;
    var->evidence_span = span;
    return true;
  }
  const TypeId existing = resolve(*var->binding);
  if (existing == incoming) return true;
  // Same-priority evidence must agree; remaining cases follow S10.4.R01.2 priority.
  if (origin < var->origin) {
    var->binding = incoming;
    var->origin = origin;
    var->evidence_span = span;
    return true;
  }
  if (origin > var->origin) return true;
  var->conflict_type = incoming;
  var->conflict_origin = origin;
  var->conflict_span = span;
  return false;
}

bool InferenceContext::bind_variable(TypeId var_id, TypeId other_id, InferenceOrigin origin,
                                     Span span) {
  const auto root_of = [&](TypeId id) {
    TypeId current = types_.unqualified(id);
    for (int guard = 0; guard < 64; ++guard) {
      const InferenceVar* var = find(current);
      if (var == nullptr || !var->binding.has_value()) return current;
      const TypeId next = types_.unqualified(*var->binding);
      if (!(types_.is_infer(next) && owns(next))) return current;
      if (next == current) return current;
      current = next;
    }
    return current;
  };
  const TypeId ra = root_of(var_id);
  const TypeId rb = root_of(other_id);
  if (ra == rb) return true;
  InferenceVar* a = find(ra);
  InferenceVar* b = find(rb);
  if (a == nullptr || b == nullptr) return false;
  const auto has_concrete = [&](const InferenceVar* var) {
    if (!var->binding.has_value()) return false;
    const TypeId next = types_.unqualified(*var->binding);
    return !(types_.is_infer(next) && owns(next));
  };
  const bool a_concrete = has_concrete(a);
  const bool b_concrete = has_concrete(b);
  if (!a_concrete && !b_concrete) {
    a->binding = rb;
    a->origin = origin;
    a->evidence_span = span;
    return true;
  }
  if (!a_concrete && b_concrete) {
    a->binding = rb;
    a->origin = origin;
    a->evidence_span = span;
    return true;
  }
  if (a_concrete && !b_concrete) {
    b->binding = ra;
    b->origin = origin;
    b->evidence_span = span;
    return true;
  }
  const TypeId ca = types_.unqualified(*a->binding);
  const TypeId cb = types_.unqualified(*b->binding);
  if (ca == cb) {
    if (b->origin < a->origin) {
      a->binding = rb;
      a->origin = origin;
    } else {
      b->binding = ra;
      b->origin = origin;
    }
    return true;
  }
  if (a->origin < b->origin) {
    b->binding = ra;
    b->origin = origin;
    return true;
  }
  if (b->origin < a->origin) {
    a->binding = rb;
    a->origin = origin;
    return true;
  }
  b->conflict_type = ca;
  b->conflict_origin = origin;
  b->conflict_span = span;
  return false;
}

bool InferenceContext::all_bound() const {
  for (const InferenceVar& var : vars_) {
    if (!var.binding.has_value()) return false;
  }
  return true;
}

void HirBuilder::begin_inference() {
  inference_resolve_tentative_ = false;
  inference_constraints_.clear();
  inference_ = std::make_unique<InferenceContext>(types_);
  infer_expr_mark_ = unit_.expr_count();
  infer_stmt_mark_ = unit_.stmt_count();
  infer_func_mark_ = unit_.function_count();
  infer_body_mark_ = bodies_.size();
  infer_owner_func_ = current_func_id_;
  infer_owner_local_mark_ = current_ != nullptr ? current_->locals.size() : 0;
}

TypeId HirBuilder::add_inference_var(InternedString param, Span span) {
  if (!inference_) begin_inference();
  const std::string display =
      param.valid() ? std::string(interner_.view(param)) : std::string("?");
  return inference_->add_var(param, "?" + display, span);
}

bool HirBuilder::inference_mentions_type(TypeId type, TypeId var) const {
  if (!types_.valid(type) || !types_.contains_infer(type)) return false;
  std::unordered_set<std::uint32_t> seen;
  const std::function<bool(TypeId)> visit = [&](TypeId current) -> bool {
    if (!types_.valid(current)) return false;
    const TypeId base = types_.unqualified(current);
    if (base == var) return true;
    if (!types_.contains_infer(base)) return false;
    if (!seen.insert(base.value()).second) return false;
    const TypeInfo& info = types_.info(base);
    if (info.kind == TypeKind::Inference) return false;
    if (info.kind == TypeKind::Pointer || info.kind == TypeKind::Weak ||
        info.kind == TypeKind::Array || info.kind == TypeKind::DynamicArray ||
        types_.is_elements(base)) {
      return visit(info.element);
    }
    if (info.kind == TypeKind::FunctionPointer || info.kind == TypeKind::Delegate) {
      if (visit(info.element)) return true;
      for (const StructField& field : info.fields) {
        if (visit(field.type)) return true;
      }
      return false;
    }
    const auto inst = generic_instance_args_.find(base.value());
    if (inst != generic_instance_args_.end()) {
      for (TypeId argument : inst->second.type_arguments) {
        if (visit(argument)) return true;
      }
    }
    for (const VariantAlt& alt : info.alternatives) {
      for (TypeId payload : alt.payload) {
        if (visit(payload)) return true;
      }
    }
    for (const StructField& field : info.fields) {
      if (visit(field.type)) return true;
    }
    return false;
  };
  return visit(type);
}

bool HirBuilder::unify_inference(TypeId pattern, TypeId actual, InferenceOrigin origin,
                                 Span span) {
  if (!inference_) return true;
  if (!types_.valid(pattern) || !types_.valid(actual)) return true;
  if (types_.is_error(pattern) || types_.is_error(actual)) return true;
  // A variable pattern carries its own evidence even when a lower-priority source bound
  // it earlier (for example an expected type before the argument type is known).
  const TypeId pbase_raw = types_.unqualified(pattern);
  const TypeId abase_raw = types_.unqualified(actual);
  if (inference_->owns(pbase_raw)) {
    const auto record = [&](bool ok) {
      return ok ? true
                : (origin == InferenceOrigin::Expected ||
                   origin == InferenceOrigin::Receiver);
    };
    if (inference_->owns(abase_raw)) {
      return record(inference_->bind_variable(pbase_raw, abase_raw, origin, span));
    }
    const TypeId incoming = inference_->resolve(actual);
    if (incoming == pbase_raw) return true;
    if (inference_mentions_type(incoming, pbase_raw)) return false;
    return record(inference_->bind(pbase_raw, incoming, origin, span));
  }
  if (inference_->owns(abase_raw)) {
    const TypeId outgoing = inference_->resolve(pattern);
    if (outgoing == abase_raw) return true;
    if (inference_mentions_type(outgoing, abase_raw)) return false;
    const bool ok = inference_->bind(abase_raw, outgoing, origin, span);
    return ok ? true
              : (origin == InferenceOrigin::Expected ||
                 origin == InferenceOrigin::Receiver);
  }
  const TypeId p = inference_->resolve(pattern);
  const TypeId a = inference_->resolve(actual);
  if (p == a) return true;
  const TypeId pb = types_.unqualified(p);
  const TypeId ab = types_.unqualified(a);
  if (pb == ab) return true;
  const TypeKind pk = types_.kind(pb);
  const TypeKind ak = types_.kind(ab);
  const bool pattern_depends = types_.contains_infer(pb);
  const bool actual_depends = types_.contains_infer(ab);
  if (!pattern_depends && !actual_depends) {
    // Concrete types are validated by the normal conversion rules.
    return true;
  }
  const auto mismatch = [&]() -> bool {
    // S10.4.R01.3: a target shape mismatch is ignored; argument mismatches fail.
    return origin == InferenceOrigin::Expected || origin == InferenceOrigin::Receiver;
  };
  if (pk == TypeKind::Pointer &&
      (ak == TypeKind::Pointer || ak == TypeKind::Array)) {
    // Static arrays decay to pointers for parameter patterns (S10.4.R03.2); the
    // concrete conversion rules still validate the resulting type after solving.
    if (!unify_inference(types_.info(pb).element, types_.info(ab).element, origin, span)) {
      return mismatch();
    }
    return true;
  }
  if (pk == TypeKind::Weak && ak == TypeKind::Weak) {
    if (!unify_inference(types_.info(pb).element, types_.info(ab).element, origin, span)) {
      return mismatch();
    }
    return true;
  }
  if (pk == TypeKind::DynamicArray &&
      (ak == TypeKind::DynamicArray || ak == TypeKind::Array)) {
    if (!unify_inference(types_.info(pb).element, types_.info(ab).element, origin, span)) {
      return mismatch();
    }
    return true;
  }
  if (pk == TypeKind::Array && ak == TypeKind::Array &&
      types_.info(pb).length == types_.info(ab).length) {
    if (!unify_inference(types_.info(pb).element, types_.info(ab).element, origin, span)) {
      return mismatch();
    }
    return true;
  }
  if (types_.is_elements(pb) &&
      (types_.is_elements(ab) || types_.kind(ab) == TypeKind::Array ||
       types_.is_dynamic_array(ab))) {
    if (!unify_inference(types_.info(pb).element, types_.info(ab).element, origin, span)) {
      return mismatch();
    }
    return true;
  }
  if (types_.is_elements(ab) && types_.is_elements(pb)) {
    if (!unify_inference(types_.info(pb).element, types_.info(ab).element, origin, span)) {
      return mismatch();
    }
    return true;
  }
  const auto is_callable = [&](TypeKind kind) {
    return kind == TypeKind::Delegate || kind == TypeKind::FunctionPointer;
  };
  if (is_callable(pk) && is_callable(ak)) {
    const TypeInfo& pi = types_.info(pb);
    const TypeInfo& ai = types_.info(ab);
    if (pi.fields.size() != ai.fields.size() || pi.param_modes != ai.param_modes) {
      return mismatch();
    }
    for (std::size_t i = 0; i < pi.fields.size(); ++i) {
      if (!unify_inference(pi.fields[i].type, ai.fields[i].type, origin, span)) {
        return mismatch();
      }
    }
    if (!unify_inference(pi.element, ai.element, origin, span)) return mismatch();
    return true;
  }
  const auto pinst = generic_instance_args_.find(pb.value());
  const auto ainst = generic_instance_args_.find(ab.value());
  if (pinst != generic_instance_args_.end() && ainst != generic_instance_args_.end() &&
      pinst->second.name == ainst->second.name &&
      pinst->second.type_arguments.size() == ainst->second.type_arguments.size() &&
      pinst->second.value_arguments == ainst->second.value_arguments) {
    for (std::size_t i = 0; i < pinst->second.type_arguments.size(); ++i) {
      if (!unify_inference(pinst->second.type_arguments[i],
                           ainst->second.type_arguments[i], origin, span)) {
        return mismatch();
      }
    }
    return true;
  }
  return mismatch();
}

TypeId HirBuilder::substitute_inference_type(TypeId type) {
  if (!inference_ || !types_.valid(type)) return type;
  const TypeId base = types_.unqualified(type);
  if (types_.is_infer(base)) {
    const InferenceVar* var = inference_->find(base);
    if (var == nullptr || !var->binding.has_value()) return type;
    const TypeId resolved = inference_->resolve_substitution(
        base, inference_resolve_tentative_);
    if (resolved == base || types_.is_infer(resolved)) return type;
    const TypeId inner = substitute_inference_type(resolved);
    return types_.is_const(type) ? types_.const_type(inner) : inner;
  }
  if (!types_.contains_infer(base)) return type;
  if (types_.is_const(type)) {
    const TypeId inner = substitute_inference_type(base);
    if (inner == base) return type;
    if (types_.is_error(inner)) return types_.error_type();
    return types_.const_type(inner);
  }
  const TypeInfo& info = types_.info(base);
  if (info.kind == TypeKind::Pointer) {
    const TypeId element = substitute_inference_type(info.element);
    return element == info.element ? type : types_.pointer_to(element);
  }
  if (info.kind == TypeKind::Weak) {
    const TypeId element = substitute_inference_type(info.element);
    return element == info.element ? type : types_.weak_to(element);
  }
  if (info.kind == TypeKind::Array) {
    const TypeId element = substitute_inference_type(info.element);
    return element == info.element ? type : types_.array_of(element, info.length);
  }
  if (info.kind == TypeKind::DynamicArray) {
    const TypeId element = substitute_inference_type(info.element);
    return element == info.element ? type : types_.dynamic_array_of(element);
  }
  if (types_.is_elements(base)) {
    const TypeId element = substitute_inference_type(info.element);
    return element == info.element ? type : types_.elements_type(element);
  }
  if (info.kind == TypeKind::FunctionPointer || info.kind == TypeKind::Delegate) {
    bool changed = false;
    std::vector<TypeId> params;
    params.reserve(info.fields.size());
    for (const StructField& field : info.fields) {
      const TypeId substituted = substitute_inference_type(field.type);
      changed = changed || substituted != field.type;
      params.push_back(substituted);
    }
    const TypeId return_type = substitute_inference_type(info.element);
    changed = changed || return_type != info.element;
    if (!changed) return type;
    if (info.kind == TypeKind::FunctionPointer) {
      return types_.function_pointer_type(params, return_type, info.is_unsafe,
                                          info.is_noexcept, info.param_modes);
    }
    return types_.delegate_type(params, return_type, info.is_unsafe, info.is_noexcept,
                                info.param_modes);
  }
  const auto instance = generic_instance_args_.find(base.value());
  if (instance == generic_instance_args_.end()) return type;
  const std::string& name = instance->second.name;
  const std::vector<std::int64_t> value_arguments = instance->second.value_arguments;
  std::vector<TypeId> arguments;
  bool changed = false;
  arguments.reserve(instance->second.type_arguments.size());
  for (TypeId argument : instance->second.type_arguments) {
    const TypeId substituted = substitute_inference_type(argument);
    changed = changed || substituted != argument;
    arguments.push_back(substituted);
  }
  if (!changed) return type;
  if (name == "Option" && arguments.size() == 1) {
    return option_variant_type(arguments[0], Span{});
  }
  if (name == "Result" && arguments.size() == 2) {
    return result_variant_type(arguments[0], arguments[1], Span{});
  }
  if (types_.is_interface(base)) {
    const auto declaration = interface_instance_decls_.find(base.value());
    if (declaration != interface_instance_decls_.end()) {
      return instantiate_interface(declaration->second.first, declaration->second.second,
                                   arguments, value_arguments,
                                   declaration->second.first->span);
    }
    return type;
  }
  if (info.kind == TypeKind::Variant) {
    const auto declaration = generic_variant_decls_.find(name);
    if (declaration != generic_variant_decls_.end() && !declaration->second.empty()) {
      return instantiate_generic_variant(
          select_generic_variant(declaration->second, arguments, Span{}), arguments,
          Span{});
    }
  } else if (info.kind == TypeKind::Union) {
    const auto declaration = generic_union_decls_.find(name);
    if (declaration != generic_union_decls_.end() && !declaration->second.empty()) {
      return instantiate_generic_union(
          select_generic_union(declaration->second, arguments, value_arguments, Span{}),
          arguments, value_arguments, Span{});
    }
  } else {
    const auto declaration = generic_decls_.find(name);
    if (declaration != generic_decls_.end() && !declaration->second.empty()) {
      return instantiate_generic_class(
          select_generic_class(declaration->second, arguments, value_arguments, Span{}),
          arguments, value_arguments, Span{});
    }
  }
  return type;
}

TypeId HirBuilder::resolve_target_expected(TypeId expected) {
  if (!inference_active() || !types_.valid(expected)) return expected;
  // A structured expected type keeps its inference holes: variant/aggregate/lambda
  // construction unifies holes with argument evidence (arguments outrank the target).
  // Only a bare unbound type parameter needs the target's already-known shape.
  if (!types_.is_infer(types_.unqualified(expected))) return expected;
  const bool saved = inference_resolve_tentative_;
  inference_resolve_tentative_ = true;
  const TypeId resolved = substitute_inference_type(expected);
  inference_resolve_tentative_ = saved;
  return types_.contains_infer(resolved) ? expected : resolved;
}

void HirBuilder::refresh_inference_journal() {
  if (!inference_) return;
  for (std::uint32_t index = static_cast<std::uint32_t>(infer_expr_mark_);
       index < unit_.expr_count(); ++index) {
    hir::HirExpr& expr = unit_.expr(HirExprId{index});
    expr.type = substitute_inference_type(expr.type);
    std::visit(
        [&](auto& data) {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, hir::HirNewArray>) {
            data.element = substitute_inference_type(data.element);
            data.leaf = substitute_inference_type(data.leaf);
          } else if constexpr (std::is_same_v<T, hir::HirMakeCapturingDelegate>) {
            data.env_type = substitute_inference_type(data.env_type);
          } else if constexpr (std::is_same_v<T, hir::HirExternStore>) {
            data.type = substitute_inference_type(data.type);
          } else if constexpr (std::is_same_v<T, hir::HirDynamicUpcast>) {
            data.target_interface = substitute_inference_type(data.target_interface);
          } else if constexpr (std::is_same_v<T, hir::HirDynamicIs>) {
            data.concrete = substitute_inference_type(data.concrete);
          } else if constexpr (std::is_same_v<T, hir::HirDynamicCast>) {
            data.concrete = substitute_inference_type(data.concrete);
          } else if constexpr (std::is_same_v<T, hir::HirDynamicCall>) {
            data.interface_type = substitute_inference_type(data.interface_type);
          } else if constexpr (std::is_same_v<T, hir::HirGlobalAddress>) {
            data.base_type = substitute_inference_type(data.base_type);
          }
        },
        expr.data);
  }
  for (std::uint32_t index = static_cast<std::uint32_t>(infer_stmt_mark_);
       index < unit_.stmt_count(); ++index) {
    hir::HirStmt& stmt = unit_.stmt(HirStmtId{index});
    std::visit(
        [&](auto& data) {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, hir::HirCatch>) {
            data.type = substitute_inference_type(data.type);
          } else if constexpr (std::is_same_v<T, hir::HirZeroPlace>) {
            data.type = substitute_inference_type(data.type);
          } else if constexpr (std::is_same_v<T, hir::HirInitPlace>) {
            data.type = substitute_inference_type(data.type);
          } else if constexpr (std::is_same_v<T, hir::HirExternStore>) {
            data.type = substitute_inference_type(data.type);
          } else if constexpr (std::is_same_v<T, hir::HirTry>) {
            for (hir::HirCatch& clause : data.catches) {
              clause.type = substitute_inference_type(clause.type);
            }
          }
        },
        stmt.data);
  }
  const auto patch_function = [&](std::uint32_t function_index,
                                  std::size_t local_begin) {
    if (function_index >= unit_.function_count()) return;
    hir::HirFunction& function = unit_.function(FuncId{function_index});
    function.return_type = substitute_inference_type(function.return_type);
    for (std::size_t i = local_begin; i < function.locals.size(); ++i) {
      function.locals[i].type = substitute_inference_type(function.locals[i].type);
    }
  };
  if (infer_owner_func_.valid()) {
    patch_function(infer_owner_func_.value(), infer_owner_local_mark_);
  }
  for (std::uint32_t index = static_cast<std::uint32_t>(infer_func_mark_);
       index < unit_.function_count(); ++index) {
    patch_function(index, 0);
  }
  for (std::size_t index = infer_body_mark_; index < bodies_.size(); ++index) {
    BodyEntry& entry = bodies_[index];
    entry.owner = substitute_inference_type(entry.owner);
    for (auto& [parameter, binding] : entry.bindings) {
      (void)parameter;
      binding = substitute_inference_type(binding);
    }
  }
}

bool HirBuilder::inference_needs_deferred_argument(TypeId expected,
                                                   const ast::Expr& expr) const {
  if (!inference_ || !types_.valid(expected)) return false;
  const TypeId base = types_.unqualified(expected);
  if (!types_.is_infer(base)) return false;
  const InferenceVar* var = inference_->find(base);
  if (var == nullptr) return false;
  // A concrete binding fixed by an explicit type argument or another argument is final
  // (up to a same-priority conflict, which is diagnosed separately); only an unbound,
  // unresolved-chain, or lower-priority binding depends on later evidence.
  if (var->binding.has_value() && var->origin <= InferenceOrigin::Argument &&
      inference_->resolve_bound(base).has_value()) {
    return false;
  }
  switch (expr.kind) {
    case ast::NodeKind::NullLiteral: return true;
    case ast::NodeKind::IntLiteral: {
      // An unsuffixed integer literal adapts to whatever type the other arguments bind;
      // binding it first would fix T to its default int before the variable arrives.
      const auto& literal = static_cast<const ast::IntLiteral&>(expr);
      return literal.suffix == IntSuffix::None;
    }
    case ast::NodeKind::Unary: {
      const auto& unary = static_cast<const ast::UnaryExpr&>(expr);
      if (unary.op == UnaryOp::Negate && unary.operand != nullptr &&
          unary.operand->kind == ast::NodeKind::IntLiteral) {
        return static_cast<const ast::IntLiteral&>(*unary.operand).suffix ==
               IntSuffix::None;
      }
      return false;
    }
    case ast::NodeKind::Identifier: {
      const auto& identifier = static_cast<const ast::IdentifierExpr&>(expr);
      return interner_.view(identifier.name) == "None";
    }
    case ast::NodeKind::ArrayLiteral: {
      const auto& literal = static_cast<const ast::ArrayLiteralExpr&>(expr);
      return !literal.bracketed || literal.elements.empty();
    }
    case ast::NodeKind::Call: {
      const auto& call = static_cast<const ast::CallExpr&>(expr);
      if (call.callee != nullptr && call.callee->kind == ast::NodeKind::Identifier) {
        const auto& callee = static_cast<const ast::IdentifierExpr&>(*call.callee);
        const std::string_view name = interner_.view(callee.name);
        return name == "Ok" || name == "Err";
      }
      return false;
    }
    default: return false;
  }
}

bool HirBuilder::inference_later_nonliteral_evidence(const std::vector<ast::Expr*>& args,
                                                    std::size_t index) const {
  for (std::size_t j = index + 1; j < args.size(); ++j) {
    const ast::Expr* inner = args[j];
    while (inner != nullptr && inner->kind == ast::NodeKind::Paren) {
      inner = static_cast<const ast::ParenExpr*>(inner)->inner;
    }
    if (inner != nullptr && inner->kind == ast::NodeKind::Unary) {
      const auto& unary = static_cast<const ast::UnaryExpr&>(*inner);
      if (unary.op == ast::UnaryOp::Negate) inner = unary.operand;
    }
    if (inner == nullptr) continue;
    switch (inner->kind) {
      case ast::NodeKind::IntLiteral:
      case ast::NodeKind::FloatLiteral:
      case ast::NodeKind::BoolLiteral:
      case ast::NodeKind::CharLiteral:
      case ast::NodeKind::StringLiteral:
      case ast::NodeKind::NullLiteral: continue;
      default: break;
    }
    return true;
  }
  return false;
}

HirExprId HirBuilder::build_deferred_argument(const ast::Expr& expr, TypeId expected,
                                              std::size_t pending_position) {
  TypeId concrete = substitute_inference_type(expected);
  if (types_.contains_infer(concrete)) concrete = types_.error_type();
  const std::size_t before = pending_stmts_.size();
  const HirExprId value = build_expr(expr, concrete);
  if (pending_stmts_.size() > before) {
    std::vector<HirStmtId> added(pending_stmts_.begin() + before, pending_stmts_.end());
    pending_stmts_.erase(pending_stmts_.begin() + before, pending_stmts_.end());
    const std::size_t at =
        std::min(pending_position, pending_stmts_.size());
    pending_stmts_.insert(pending_stmts_.begin() + at, added.begin(), added.end());
  }
  return value;
}

void HirBuilder::finish_inference(bool root) {
  if (!root) return;
  inference_resolve_tentative_ = true;
  refresh_inference_journal();
  for (DeferredConstraint& check : inference_constraints_) {
    check.argument = substitute_inference_type(check.argument);
    for (auto& [parameter, type] : check.type_bindings) {
      (void)parameter;
      type = substitute_inference_type(type);
    }
    if (types_.contains_infer(check.argument) || types_.is_error(check.argument)) {
      continue;
    }
    deferred_constraints_.push_back(std::move(check));
  }
  inference_constraints_.clear();
  inference_resolve_tentative_ = false;
  if (inference_) {
    inference_.reset();
    infer_expr_mark_ = 0;
    infer_stmt_mark_ = 0;
    infer_func_mark_ = 0;
    infer_body_mark_ = 0;
    infer_owner_func_ = FuncId{};
    infer_owner_local_mark_ = 0;
  }
}

}  // namespace muc
