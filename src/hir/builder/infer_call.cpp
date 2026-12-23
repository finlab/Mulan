// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      call and method return-type queries over overload/generic candidates
// not:       expression type rules or generic declaration matching (see infer_expr.cpp, infer_generic.cpp)
// pass:      sema → hir
// concept:   call type inference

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

std::optional<TypeId> HirBuilder::infer_overload_return(
    const std::vector<FuncId>& candidates, std::size_t first_param,
    const ast::CallExpr& call, TypeId expected, InferQueryState& state, bool& any_viable) {
  (void)expected;
  (void)state;
  any_viable = false;
  if (candidates.empty()) return std::nullopt;
  const std::vector<CallArgumentInfo> arguments = classify_call_arguments(call.args);
  struct Viable {
    FuncId id;
    std::vector<std::pair<int, int>> quality;
  };
  std::vector<Viable> viable;
  for (FuncId id : candidates) {
    if (!id.valid()) continue;
    if (auto quality =
            match_concrete_candidate(id, first_param, call.args, arguments, &state);
        quality.has_value()) {
      viable.push_back({id, std::move(*quality)});
    }
  }
  if (viable.empty()) return std::nullopt;
  any_viable = true;
  if (viable.size() == 1) return infer_callee_result_type(viable.front().id);
  for (const Viable& candidate : viable) {
    bool best = true;
    for (const Viable& other : viable) {
      if (other.id.value() == candidate.id.value()) continue;
      if (!quality_dominates(candidate.quality, other.quality)) {
        best = false;
        break;
      }
    }
    if (best) return infer_callee_result_type(candidate.id);
  }
  const TypeId common = infer_callee_result_type(viable.front().id);
  for (const Viable& other : viable) {
    if (!type_id_equal_unqualified(types_, infer_callee_result_type(other.id), common)) {
      return std::nullopt;
    }
  }
  return common;
}

std::optional<TypeId> HirBuilder::infer_field_call_impl(const ast::CallExpr& call,
                                                        TypeId expected, InferQueryState& state) {
  if (call.callee == nullptr || call.callee->kind != ast::NodeKind::Field) {
    return std::nullopt;
  }
  const auto& member = static_cast<const ast::FieldExpr&>(*call.callee);
  if (member.base == nullptr) return std::nullopt;
  const std::string_view member_name = interner_.view(member.field);
  if (!member.arrow) {
    if (const auto owner = static_call_owner(*member.base); owner.has_value()) {
      if (const auto static_id = find_static_method(*owner, member.field);
          static_id.has_value()) {
        return infer_callee_result_type(*static_id);
      }
      if (types_.is_interface(types_.unqualified(*owner))) {
        const TypeId iface = types_.unqualified(*owner);
        if (const auto* signatures = interface_signatures(iface); signatures != nullptr) {
          for (const InterfaceSig& signature : *signatures) {
            if (signature.is_static && !signature.is_operator &&
                signature.name == member.field) {
              return substitute_self_type(signature.return_type, iface);
            }
          }
        }
      }
    }
  }
  const auto base = infer_expr_impl(*member.base, TypeId{}, state);
  if (!base.has_value() || !types_.valid(*base)) return std::nullopt;
  const TypeId base_unqualified = types_.unqualified(*base);
  if (types_.is_variant(base_unqualified) &&
      variant_alt(base_unqualified, member_name).has_value()) {
    return base_unqualified;
  }
  TypeId receiver_type = *base;
  if (member.arrow) {
    if (!types_.is_pointer(types_.unqualified(receiver_type))) return std::nullopt;
    receiver_type = types_.info(types_.unqualified(receiver_type)).element;
  }
  const TypeId receiver_unqualified = types_.unqualified(receiver_type);
  if (!member.arrow && member_name == "length" && call.args.empty() &&
      types_.kind(receiver_unqualified) == TypeKind::Array) {
    return types_.isize_type();
  }
  if (types_.is_weak(receiver_unqualified) && member_name == "upgrade" &&
      call.args.empty()) {
    return option_variant_type(types_.info(receiver_unqualified).element, call.span);
  }
  if (!member.arrow) {
    if (const auto owner = static_call_owner(*member.base); owner.has_value()) {
      const GenericMethodResolution generic =
          resolve_generic_method_decl(*owner, member.field);
      if (!generic.candidates.empty()) {
        std::vector<std::optional<TypeId>> results;
        bool undecidable = false;
        std::vector<std::pair<const GenericMethodDecl*, TypeId>> viable_generic;
        for (const GenericMethodDecl& candidate : generic.candidates) {
          if (candidate.declaration == nullptr) continue;
          if (!candidate.declaration->is_static_method) continue;
          bool rejected = false;
          auto result = infer_generic_decl_return(*candidate.declaration, candidate.unit,
                                                  candidate.owner_bindings, call, expected,
                                                  state, rejected);
          if (result.has_value()) {
            viable_generic.emplace_back(&candidate, *result);
          } else if (!rejected) {
            undecidable = true;
          }
        }
        if (!undecidable && !viable_generic.empty()) {
          std::vector<std::pair<const GenericMethodDecl*, TypeId>> ordered;
          std::vector<bool> consumed(viable_generic.size(), false);
          for (std::size_t i = 0; i < viable_generic.size(); ++i) {
            if (consumed[i]) continue;
            std::vector<std::size_t> members;
            for (std::size_t j = i; j < viable_generic.size(); ++j) {
              if (consumed[j]) continue;
              if (j == i ||
                  (viable_generic[i].first->unit == viable_generic[j].first->unit &&
                   same_generic_signature(*viable_generic[i].first->declaration,
                                          *viable_generic[j].first->declaration))) {
                consumed[j] = true;
                members.push_back(j);
              }
            }
            std::size_t winner = members.front();
            for (std::size_t member_index : members) {
              if (func_has_where(*viable_generic[member_index].first->declaration)) {
                winner = member_index;
                break;
              }
            }
            ordered.push_back(viable_generic[winner]);
          }
          if (ordered.size() == 1) return ordered.front().second;
          const TypeId first = ordered.front().second;
          bool same = true;
          for (const auto& entry : ordered) {
            if (!type_id_equal_unqualified(types_, entry.second, first)) {
              same = false;
              break;
            }
          }
          if (same) return first;
          return std::nullopt;
        }
        if (undecidable) return std::nullopt;
      }
    }
  }
  if (types_.is_interface_value(receiver_unqualified)) {
    const TypeId iface = types_.is_dynamic_interface(receiver_unqualified)
                             ? types_.info(receiver_unqualified).element
                             : receiver_unqualified;
    if (const auto* signatures = interface_signatures(iface); signatures != nullptr) {
      for (const InterfaceSig& signature : *signatures) {
        if (signature.is_operator || signature.name != member.field) continue;
        return substitute_self_type(signature.return_type, iface);
      }
    }
    return std::nullopt;
  }
  if (!types_.is_struct(receiver_unqualified) && !types_.is_class(receiver_unqualified) &&
      !types_.is_union(receiver_unqualified) && !types_.is_variant(receiver_unqualified)) {
    return std::nullopt;
  }
  if (const auto field_type = [&]() -> std::optional<TypeId> {
        if (types_.is_union(receiver_unqualified)) return std::nullopt;
        for (const StructField& field : types_.info(receiver_unqualified).fields) {
          if (field.name != member_name) continue;
          return field.type;
        }
        return std::nullopt;
      }();
      field_type.has_value()) {
    if (types_.is_function_pointer(*field_type) || types_.is_delegate(*field_type)) {
      return types_.info(*field_type).element;
    }
    if (!types_.is_struct(receiver_unqualified) && !types_.is_class(receiver_unqualified)) {
      return std::nullopt;
    }
  }
  MethodResolution resolution = resolve_method(receiver_type, member.field);
  const GenericMethodResolution generic_probe =
      resolve_generic_method_decl(receiver_type, member.field);
  const bool has_generic = !generic_probe.candidates.empty();
  bool single_viable = true;
  if (resolution.found && resolution.id.valid() && has_generic) {
    const std::vector<CallArgumentInfo> arguments = classify_call_arguments(call.args);
    single_viable =
        match_concrete_candidate(resolution.id, 1, call.args, arguments, &state)
            .has_value();
  }
  if (resolution.found && resolution.id.valid() && single_viable) {
    return infer_callee_result_type(resolution.id);
  }
  if (!resolution.overloads.empty()) {
    bool any_viable = false;
    if (auto result = infer_overload_return(resolution.overloads, 1, call, expected, state,
                                            any_viable);
        result.has_value()) {
      return result;
    }
    if (any_viable) return std::nullopt;
  }
  if (has_generic) {
    std::vector<std::pair<const GenericMethodDecl*, TypeId>> viable_generic;
    bool undecidable = false;
    for (const GenericMethodDecl& candidate : generic_probe.candidates) {
      if (candidate.declaration == nullptr) continue;
      if (candidate.declaration->is_static_method) continue;
      bool rejected = false;
      auto result = infer_generic_decl_return(*candidate.declaration, candidate.unit,
                                              candidate.owner_bindings, call, expected, state,
                                              rejected);
      if (result.has_value()) {
        viable_generic.emplace_back(&candidate, *result);
      } else if (!rejected) {
        undecidable = true;
      }
    }
    if (undecidable) return std::nullopt;
    if (!viable_generic.empty()) {
      std::vector<std::pair<const GenericMethodDecl*, TypeId>> ordered;
      std::vector<bool> consumed(viable_generic.size(), false);
      for (std::size_t i = 0; i < viable_generic.size(); ++i) {
        if (consumed[i]) continue;
        std::vector<std::size_t> members;
        for (std::size_t j = i; j < viable_generic.size(); ++j) {
          if (consumed[j]) continue;
          if (j == i ||
              (viable_generic[i].first->unit == viable_generic[j].first->unit &&
               same_generic_signature(*viable_generic[i].first->declaration,
                                      *viable_generic[j].first->declaration))) {
            consumed[j] = true;
            members.push_back(j);
          }
        }
        std::size_t winner = members.front();
        for (std::size_t member_index : members) {
          if (func_has_where(*viable_generic[member_index].first->declaration)) {
            winner = member_index;
            break;
          }
        }
        ordered.push_back(viable_generic[winner]);
      }
      if (ordered.size() == 1) return ordered.front().second;
      const TypeId first = ordered.front().second;
      bool same = true;
      for (const auto& entry : ordered) {
        if (!type_id_equal_unqualified(types_, entry.second, first)) {
          same = false;
          break;
        }
      }
      if (same) return first;
      return std::nullopt;
    }
  }
  if (const auto promote = find_promote_member(receiver_unqualified, member_name);
      !is_this_expr(member.base) && promote.has_value() &&
      promoted_member_visible(*promote) &&
      !container_has_member(receiver_unqualified, member_name)) {
    if (promote->is_field) {
      const TypeInfo& source = types_.info(types_.unqualified(promote->source_type));
      if (promote->source_field_index < source.fields.size()) {
        const TypeId field_type = source.fields[promote->source_field_index].type;
        if (types_.is_function_pointer(field_type) || types_.is_delegate(field_type)) {
          return types_.info(field_type).element;
        }
      }
      return std::nullopt;
    }
    if (types_.is_interface_value(promote->source_type)) {
      const TypeId interface_type = types_.is_dynamic_interface(promote->source_type)
                                        ? types_.info(promote->source_type).element
                                        : promote->source_type;
      if (const auto* signatures = interface_signatures(interface_type);
          signatures != nullptr) {
        for (const InterfaceSig& signature : *signatures) {
          if (signature.name == member.field) {
            return substitute_self_type(signature.return_type, interface_type);
          }
        }
      }
      return std::nullopt;
    }
    if (const auto source_method = find_method(promote->source_type, member.field);
        source_method.has_value()) {
      return infer_callee_result_type(*source_method);
    }
  }
  return std::nullopt;
}

std::optional<TypeId> HirBuilder::infer_call_impl(const ast::CallExpr& call, TypeId expected,
                                                 InferQueryState& state) {
  if (call.callee == nullptr) return std::nullopt;
  if (call.callee->kind == ast::NodeKind::Field) {
    return infer_field_call_impl(call, expected, state);
  }
  if (call.callee->kind == ast::NodeKind::TypeName) {
    const auto& type_name = static_cast<const ast::TypeNameExpr&>(*call.callee);
    if (type_name.type == nullptr) return std::nullopt;
    return lower_type(*type_name.type);
  }
  if (call.callee->kind != ast::NodeKind::Identifier) {
    const auto callee_type = infer_expr_impl(*call.callee, TypeId{}, state);
    if (!callee_type.has_value()) return std::nullopt;
    if (types_.is_function_pointer(*callee_type) || types_.is_delegate(*callee_type)) {
      return types_.info(*callee_type).element;
    }
    return std::nullopt;
  }
  const auto& callee = static_cast<const ast::IdentifierExpr&>(*call.callee);
  const std::string_view callee_name = interner_.view(callee.name);
  if (expected.valid() && types_.is_variant(types_.unqualified(expected))) {
    const TypeId variant = types_.unqualified(expected);
    if (const auto alt = variant_alt(variant, callee_name); alt.has_value()) {
      const TypeInfo& info = types_.info(variant);
      if (*alt < info.alternatives.size() &&
          info.alternatives[*alt].payload.size() == call.args.size()) {
        return variant;
      }
    }
  }
  if (const auto type = peek_type(callee_name); type.has_value()) return type;
  if (aliases_.contains(std::string(callee_name))) {
    if (const auto alias = find_alias(callee_name, call.span); alias.has_value()) {
      return expand_alias(*alias, {}, {}, call.span);
    }
  }
  if (const auto local = find_local(callee.name); local.has_value()) {
    const hir::HirLocal& info = current_->locals[local->value()];
    TypeId callee_type = info.type;
    if (local != current_this_ && info.is_ref && types_.is_pointer(callee_type)) {
      callee_type = types_.unqualified(types_.info(callee_type).element);
    }
    if (types_.is_function_pointer(callee_type) || types_.is_delegate(callee_type)) {
      return types_.info(callee_type).element;
    }
  }
  if (const auto external = find_extern_var(callee.name, call.span, false);
      external.has_value() &&
      (types_.is_function_pointer(external->type) || types_.is_delegate(external->type))) {
    return types_.info(external->type).element;
  }
  if (expected.valid() && !types_.is_error(expected)) {
    const TypeId target = types_.unqualified(expected);
    if (const auto instance = generic_instance_args_.find(target.value());
        instance != generic_instance_args_.end() && instance->second.name == callee_name) {
      if (const auto generic = generic_decls_.find(std::string(callee_name));
          generic != generic_decls_.end() && !generic->second.empty() &&
          generic->second.front().declaration != nullptr &&
          !generic->second.front().declaration->is_class) {
        return target;
      }
    }
  }
  std::vector<FuncId> visible_mulan;
  std::vector<FuncId> visible_extern;
  if (const auto found = function_symbols_.find(callee.name);
      found != function_symbols_.end()) {
    for (const FunctionSymbol& symbol : found->second) {
      if (!symbol.id.valid() || symbol.id.value() >= unit_.functions.size()) continue;
      if (!can_see(symbol.unit, symbol.visibility)) continue;
      const hir::HirFunction& fn = unit_.function(symbol.id);
      if (fn.is_extern) {
        visible_extern.push_back(symbol.id);
      } else if (!fn.is_export) {
        visible_mulan.push_back(symbol.id);
      }
    }
  }
  const std::vector<const GenericFuncDecl*> generic_candidates =
      find_generic_functions(std::string(callee_name));
  const bool has_visible_mulan = !visible_mulan.empty() || !generic_candidates.empty();
  if (call.type_args.empty() && !visible_mulan.empty()) {
    bool any_viable = false;
    if (auto result = infer_overload_return(visible_mulan, 0, call, expected, state,
                                            any_viable);
        result.has_value()) {
      return result;
    }
    if (any_viable) return std::nullopt;
  }
  if (!generic_candidates.empty()) {
    struct ViableGeneric {
      const GenericFuncDecl* generic;
      TypeId result;
    };
    std::vector<ViableGeneric> viable;
    bool undecidable = false;
    for (const GenericFuncDecl* generic : generic_candidates) {
      if (generic == nullptr || generic->declaration == nullptr) continue;
      bool rejected = false;
      auto result = infer_generic_decl_return(*generic->declaration, generic->unit, {}, call,
                                              expected, state, rejected);
      if (result.has_value()) {
        viable.push_back({generic, *result});
      } else if (!rejected) {
        undecidable = true;
      }
    }
    if (undecidable) return std::nullopt;
    if (!viable.empty()) {
      std::vector<ViableGeneric> ordered;
      std::vector<bool> consumed(viable.size(), false);
      for (std::size_t i = 0; i < viable.size(); ++i) {
        if (consumed[i]) continue;
        std::vector<std::size_t> members;
        for (std::size_t j = i; j < viable.size(); ++j) {
          if (consumed[j]) continue;
          if (j == i ||
              (viable[i].generic->unit == viable[j].generic->unit &&
               same_generic_signature(*viable[i].generic->declaration,
                                      *viable[j].generic->declaration))) {
            consumed[j] = true;
            members.push_back(j);
          }
        }
        std::size_t winner = members.front();
        for (std::size_t member : members) {
          if (func_has_where(*viable[member].generic->declaration)) {
            winner = member;
            break;
          }
        }
        ordered.push_back(viable[winner]);
      }
      if (ordered.size() == 1) return ordered.front().result;
      const TypeId first = ordered.front().result;
      bool same = true;
      for (const auto& entry : ordered) {
        if (!type_id_equal_unqualified(types_, entry.result, first)) {
          same = false;
          break;
        }
      }
      if (same) return first;
      return std::nullopt;
    }
  }
  if (!has_visible_mulan && !visible_extern.empty()) {
    for (FuncId id : visible_extern) {
      const hir::HirFunction& fn = unit_.function(id);
      const std::size_t arg_count = call.args.size();
      if (arg_count == fn.params.size() ||
          (fn.is_variadic && arg_count >= fn.params.size())) {
        return infer_callee_result_type(id);
      }
    }
    return std::nullopt;
  }
  return std::nullopt;
}

}  // namespace muc
