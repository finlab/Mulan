// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      function declaration and extern signature matching
// not:       function body building (see bodies.cpp)
// pass:      sema → hir
// concept:   function declarations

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

bool HirBuilder::extern_signature_matches(const ast::FuncDecl& declaration,
                                          const hir::HirFunction& existing) {
  if (!existing.is_extern || existing.is_variadic != declaration.is_variadic) {
    return false;
  }
  const TypeId return_type = declaration.return_type != nullptr
                                 ? lower_type(*declaration.return_type)
                                 : types_.void_type();
  if (!types_.const_compatible(existing.return_type, return_type) ||
      existing.params.size() != declaration.params.size()) {
    return false;
  }
  for (std::size_t i = 0; i < declaration.params.size(); ++i) {
    const ast::Param& param = declaration.params[i];
    const TypeId type = param.type != nullptr ? lower_type(*param.type)
                                              : types_.error_type();
    if (!types_.const_compatible(existing.locals[existing.params[i].value()].type,
                                 type)) {
      return false;
    }
  }
  return true;
}

bool HirBuilder::same_extern_signature(const hir::HirFunction& left,
                                       const hir::HirFunction& right) const {
  if (!left.is_extern || !right.is_extern ||
      left.is_variadic != right.is_variadic ||
      !types_.const_compatible(left.return_type, right.return_type) ||
      left.params.size() != right.params.size()) {
    return false;
  }
  for (std::size_t i = 0; i < left.params.size(); ++i) {
    if (!types_.const_compatible(left.locals[left.params[i].value()].type,
                                 right.locals[right.params[i].value()].type)) {
      return false;
    }
  }
  return true;
}

bool HirBuilder::same_mulan_signature(const hir::HirFunction& left,
                                      const hir::HirFunction& right) const {
  if (left.is_extern != right.is_extern || left.params.size() != right.params.size()) {
    return false;
  }
  for (std::size_t i = 0; i < left.params.size(); ++i) {
    const hir::HirLocal& lp = left.locals[left.params[i].value()];
    const hir::HirLocal& rp = right.locals[right.params[i].value()];
    // Top-level `const` on a by-value parameter is not part of the signature.
    const hir::ParamMode lm =
        lp.mode == hir::ParamMode::Const ? hir::ParamMode::Value : lp.mode;
    const hir::ParamMode rm =
        rp.mode == hir::ParamMode::Const ? hir::ParamMode::Value : rp.mode;
    if (lm != rm) return false;
    const TypeId lt = lp.is_ref ? types_.info(lp.type).element : lp.type;
    const TypeId rt = rp.is_ref ? types_.info(rp.type).element : rp.type;
    if (types_.unqualified(lt) != types_.unqualified(rt)) return false;
  }
  return true;
}

bool HirBuilder::same_method_signature(const ast::FuncDecl& method,
                                       const hir::HirFunction& existing,
                                       bool is_static) {
  const std::size_t offset = is_static ? 0 : 1;
  if (method.params.size() + offset != existing.params.size()) return false;
  for (std::size_t i = 0; i < method.params.size(); ++i) {
    const ast::Param& param = method.params[i];
    TypeId type = param.type != nullptr ? lower_type(*param.type) : types_.error_type();
    const bool by_ref = param.mode == ast::ParamMode::Ref ||
                        param.mode == ast::ParamMode::ConstRef ||
                        param.mode == ast::ParamMode::Move;
    const hir::HirLocal& actual = existing.locals[existing.params[offset + i].value()];
    if (actual.is_ref != by_ref) return false;
    const hir::ParamMode want =
        param_mode(param.mode) == hir::ParamMode::Const ? hir::ParamMode::Value
                                                        : param_mode(param.mode);
    const hir::ParamMode got =
        actual.mode == hir::ParamMode::Const ? hir::ParamMode::Value : actual.mode;
    if (want != got) return false;
    const TypeId referent =
        actual.is_ref ? types_.info(actual.type).element : actual.type;
    if (types_.unqualified(type) != types_.unqualified(referent)) return false;
  }
  return true;
}

void HirBuilder::declare_functions() {
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    for (const ast::FuncDecl* function : programs_[unit]->functions) {
    const std::string name(interner_.view(function->name));
    const ast::Visibility visibility = effective_visibility(function->visibility);
    if (function->is_builtin && atomic_builtin_kind_for(name).has_value()) {
      std::string path;
      if (unit < programs_.size() && programs_[unit] != nullptr) {
        if (programs_[unit]->file.valid()) {
          path = std::string(sources_.file(programs_[unit]->file).path);
          for (char& character : path) {
            if (character == '\\') character = '/';
          }
        }
      }
      const bool in_std_atomic =
          (unit < programs_.size() && programs_[unit] != nullptr &&
           programs_[unit]->unit_name == "std.atomic") ||
          path.ends_with("std/atomic.mu");
      const std::size_t expected_type_params =
          (name == "spin_hint" || name == "atomic_fence") ? 0 : 1;
      const std::size_t expected_params =
          name == "spin_hint" ? 0
          : name == "atomic_fence" ? 1
          : name == "atomic_load" ? 2
          : (name == "atomic_store" || name == "atomic_swap" ||
             name == "atomic_fetch_add" || name == "atomic_fetch_sub" ||
             name == "atomic_fetch_and" || name == "atomic_fetch_or" ||
             name == "atomic_fetch_xor") ? 3
          : 5;
      if (!in_std_atomic) {
        error(function->span, DiagId::SemaUnsupported,
              "'" + name + "' builtin is only allowed in std.atomic");
        continue;
      }
      if (function->type_params.size() != expected_type_params ||
          function->params.size() != expected_params || function->is_extern ||
          function->is_export || function->is_variadic || function->is_noexcept) {
        error(function->span, DiagId::AssertBuiltinSignature,
              "'" + name + "' builtin signature is invalid");
        continue;
      }
      if (visibility != ast::Visibility::Public) {
        error(function->span, DiagId::AssertBuiltinSignature,
              "'" + name + "' builtin must be public");
        continue;
      }
      BuiltinSymbol symbol{};
      symbol.unit = static_cast<std::uint32_t>(unit);
      symbol.visibility = visibility;
      atomic_builtins_.try_emplace(name, symbol);
      continue;
    }
    if (function->is_builtin &&
        (name == "__task_group_spawn" || name == "__thread_spawn_raw" ||
         name == "__fiber_spawn_raw" || name == "__fiber_blocking_spawn_raw")) {
      std::string path;
      if (unit < programs_.size() && programs_[unit] != nullptr) {
        if (programs_[unit]->file.valid()) {
          path = std::string(sources_.file(programs_[unit]->file).path);
          for (char& character : path) {
            if (character == '\\') character = '/';
          }
        }
      }
      const bool group_spawn = name == "__task_group_spawn";
      const bool fiber_spawn =
          name == "__fiber_spawn_raw" || name == "__fiber_blocking_spawn_raw";
      const std::string unit_name = (group_spawn || fiber_spawn) ? "std.fiber" : "std.thread";
      const std::string path_suffix =
          (group_spawn || fiber_spawn) ? "std/fiber.mu" : "std/thread.mu";
      const bool in_unit =
          (unit < programs_.size() && programs_[unit] != nullptr &&
           programs_[unit]->unit_name == unit_name) ||
          path.ends_with(path_suffix);
      if (!in_unit) {
        error(function->span, DiagId::SemaUnsupported,
              "'" + name + "' builtin is only allowed in " + unit_name);
        continue;
      }
      const std::size_t expected_type_params = group_spawn ? 0 : 1;
      const std::size_t expected_params = name == "__fiber_spawn_raw" ? 3 : 2;
      if (function->type_params.size() != expected_type_params ||
          function->params.size() != expected_params || function->is_extern ||
          function->is_export || function->is_variadic || function->is_noexcept) {
        error(function->span, DiagId::AssertBuiltinSignature,
              "'" + name + "' builtin signature is invalid");
        continue;
      }
      if (visibility != ast::Visibility::Public) {
        error(function->span, DiagId::AssertBuiltinSignature,
              "'" + name + "' builtin must be public");
        continue;
      }
      BuiltinSymbol symbol{};
      symbol.unit = static_cast<std::uint32_t>(unit);
      symbol.visibility = visibility;
      if (group_spawn) {
        if (!task_group_spawn_builtin_.has_value()) task_group_spawn_builtin_ = symbol;
      } else if (fiber_spawn) {
        if (name == "__fiber_blocking_spawn_raw") {
          if (!fiber_blocking_spawn_raw_builtin_.has_value()) {
            fiber_blocking_spawn_raw_builtin_ = symbol;
          }
        } else if (!fiber_spawn_raw_builtin_.has_value()) {
          fiber_spawn_raw_builtin_ = symbol;
        }
      } else {
        if (!thread_spawn_raw_builtin_.has_value()) thread_spawn_raw_builtin_ = symbol;
      }
      continue;
    }
    if (function->is_builtin &&
        (name == "construct_at" || name == "destroy_at" || name == "array_from_block")) {
      std::string path;
      if (unit < programs_.size() && programs_[unit] != nullptr) {
        if (programs_[unit]->file.valid()) {
          path = std::string(sources_.file(programs_[unit]->file).path);
          for (char& character : path) {
            if (character == '\\') character = '/';
          }
        }
      }
      const bool in_std_mem =
          (unit < programs_.size() && programs_[unit] != nullptr &&
           programs_[unit]->unit_name == "std.mem") ||
          path.ends_with("std/mem.mu");
      if (!in_std_mem) {
        error(function->span, DiagId::SemaUnsupported,
              "'" + name + "' builtin is only allowed in std.mem");
        continue;
      }
      if (function->type_params.size() != 1 || function->params.empty() ||
          (name == "array_from_block" && function->params.size() != 1) ||
          function->is_extern || function->is_export || function->is_variadic ||
          function->is_noexcept) {
        error(function->span, DiagId::AssertBuiltinSignature,
              "'" + name + "' builtin signature is invalid");
        continue;
      }
      if (visibility != ast::Visibility::Public) {
        error(function->span, DiagId::AssertBuiltinSignature,
              "'" + name + "' builtin must be public");
        continue;
      }
      BuiltinSymbol symbol{};
      symbol.unit = static_cast<std::uint32_t>(unit);
      symbol.visibility = visibility;
      // The call site carries no function ID: recognition is by name + unit + visibility.
      if (name == "construct_at") {
        // The value and default forms are overloads of the same builtin; one symbol is
        // enough because recognition is by name, unit, and visibility.
        if (!construct_at_builtin_.has_value()) construct_at_builtin_ = symbol;
      } else if (name == "destroy_at") {
        if (!destroy_at_builtin_.has_value()) destroy_at_builtin_ = symbol;
      } else {
        if (!array_from_block_builtin_.has_value()) array_from_block_builtin_ = symbol;
      }
      continue;
    }
    if (!function->type_params.empty()) {
      if (function->is_export) {
        error(function->span, DiagId::SemaUnsupported,
              "a generic declaration cannot be 'export'ed");
        continue;
      }
      (void)validate_default_arguments(function->params, true, function->span,
                                       /*defer_const_expression=*/true);
      std::vector<GenericFuncDecl>& symbols = generic_funcs_[name];
      std::uint32_t ordinal = 0;
      bool duplicate_in_unit = false;
      for (const GenericFuncDecl& symbol : symbols) {
        if (symbol.unit != current_unit_) continue;
        if (symbol.declaration != nullptr &&
            same_generic_signature(*symbol.declaration, *function) &&
            same_constraint_list(symbol.declaration->type_constraints,
                                 function->type_constraints)) {
          error(function->span, DiagId::SemaDuplicateName,
                "duplicate generic function '" + name + "'");
          duplicate_in_unit = true;
          break;
        }
        ++ordinal;
      }
      if (!duplicate_in_unit) {
        symbols.push_back(
            GenericFuncDecl{function, current_unit_, visibility, ordinal});
      }
      continue;
    }
    bool duplicate = false;
    if (const auto found = function_symbols_.find(function->name);
        found != function_symbols_.end()) {
      for (const FunctionSymbol& symbol : found->second) {
        const bool same_unit = symbol.unit == current_unit_;
        const bool visible = symbol.visibility != ast::Visibility::Private &&
                             visibility != ast::Visibility::Private;
        if (!same_unit && !visible) continue;
        if (name == "main") {
          // `main` is the unit entry point; an imported unit's `main` does not conflict
          // with this unit's own entry (a test harness imports a unit that may define main).
          if (!same_unit) continue;
          duplicate = true;
          break;
        }
        if (same_unit) {
          const bool existing_extern =
              symbol.id.valid() && symbol.id.value() < unit_.functions.size() &&
              unit_.function(symbol.id).is_extern;
          if (function->is_extern || existing_extern) {
            duplicate = true;
            break;
          }
          // Non-extern same-unit declarations may overload; the signature check below
          // rejects an exact duplicate after the parameter types are lowered.
          continue;
        }
        // C headers are commonly bound by several units; identical `extern`
        // declarations of the same symbol are one declaration, not a conflict.
        const bool existing_extern =
            symbol.id.valid() && symbol.id.value() < unit_.functions.size() &&
            unit_.function(symbol.id).is_extern;
        if (function->is_extern || existing_extern) {
          if (function->is_extern && existing_extern &&
              !extern_signature_matches(*function, unit_.function(symbol.id))) {
            duplicate = true;
            break;
          }
          // A Mulan declaration may share a name with a C extern from another unit
          // (std.math.sqrt wraps cstd.math.sqrt): unqualified lookup prefers the Mulan
          // declaration, and the extern stays reachable through its unit qualifier.
          continue;
        }
        // Visible non-extern declarations in different units may overload too; an exact
        // duplicate signature is still rejected after lowering.
        continue;
      }
    }
    if (duplicate) {
      if (name == "main") {
        error(function->span, DiagId::SemaDuplicateName,
              "`main` cannot be overloaded (at most one `main` per unit)");
      } else {
        bool extern_mismatch = false;
        for (const FunctionSymbol& symbol : function_symbols_[function->name]) {
          if (symbol.unit != current_unit_ &&
              (symbol.visibility == ast::Visibility::Private ||
               visibility == ast::Visibility::Private)) {
            continue;
          }
          if (symbol.id.valid() && symbol.id.value() < unit_.functions.size() &&
              unit_.function(symbol.id).is_extern != function->is_extern) {
            extern_mismatch = true;
          }
        }
        if (extern_mismatch) {
          error(function->span, DiagId::SemaDuplicateName,
                "function `" + name + "` cannot be declared both `extern` and normal");
        } else {
          error(function->span, DiagId::SemaDuplicateName,
                "duplicate function '" + name + "'");
        }
      }
    }

    hir::HirFunction lowered;
    lowered.name = function->name;
    lowered.return_type =
        function->return_type ? lower_type(*function->return_type) : types_.error_type();
    if (types_.is_elements(lowered.return_type)) {
      error(function->span, DiagId::SemaTypeMismatch,
            "'Elements<T>' is a borrowed view and cannot be returned");
    }
    if ((function->is_extern || function->is_export) &&
        types_.kind(lowered.return_type) == TypeKind::Array) {
      // C functions cannot return arrays by value (S17); Mulan-internal functions can.
      error(function->span, DiagId::SemaUnsupported,
            "a C ABI function cannot return a static array by value; return a pointer");
    }
    lowered.returns_ref = function->returns_ref;
    lowered.returns_const_ref = function->returns_const_ref;
    check_ref_return_type(lowered, function->span);
    lowered.is_extern = function->is_extern;
    lowered.is_export = function->is_export;
    lowered.is_unsafe = function->is_unsafe;
    lowered.is_noexcept = function->is_noexcept;
    lowered.is_variadic = function->is_variadic;

    std::unordered_map<InternedString, bool> seen_params;
    for (const ast::Param& param : function->params) {
      TypeId type = param.type ? lower_type(*param.type) : types_.error_type();
      if (types_.is_void(type)) {
        error(param.span, DiagId::SemaVoidValue, "parameter cannot have type 'void'");
        type = types_.error_type();
      }
      if (!param.name.valid()) continue;
      if (!seen_params.emplace(param.name, true).second) {
        error(param.span, DiagId::SemaDuplicateName,
              "duplicate parameter '" + std::string(interner_.view(param.name)) + "'");
        continue;
      }
      if ((function->is_extern || function->is_export) &&
          param.mode != ast::ParamMode::Ref && param.mode != ast::ParamMode::ConstRef &&
          types_.kind(type) == TypeKind::Array) {
        // C array parameters are pointers; a by-value array parameter is not C ABI.
        error(param.span, DiagId::SemaUnsupported,
              "a C ABI function cannot take a static array by value; declare the "
              "parameter as a pointer");
      }
      if (param.mode != ast::ParamMode::Ref && param.mode != ast::ParamMode::ConstRef &&
          union_has_lifecycle_members(type)) {
        error(param.span, DiagId::SemaUnsupported,
              "a union with hook-bearing members cannot be passed by value; declare the "
              "parameter 'const ref' or as a pointer");
      }
      if ((function->is_extern || function->is_export) &&
          param.mode == ast::ParamMode::Move) {
        error(param.span, DiagId::SemaUnsupported,
              "'move' parameters are not part of the C ABI");
      }
      if ((function->is_extern || function->is_export) &&
          (param.mode == ast::ParamMode::Ref ||
           param.mode == ast::ParamMode::ConstRef)) {
        error(param.span, DiagId::SemaUnsupported,
              "'ref' and 'const ref' parameters are not part of the C ABI");
      }
      const LocalId local{static_cast<std::uint32_t>(lowered.locals.size())};
      const bool by_ref = param.mode == ast::ParamMode::Ref ||
                          param.mode == ast::ParamMode::ConstRef ||
                          param.mode == ast::ParamMode::Move;
      const TypeId local_type = by_ref ? types_.pointer_to(type) : type;
      const hir::ParamMode stored_mode =
          by_ref || param.mode == ast::ParamMode::Move ? param_mode(param.mode)
                                                       : hir::ParamMode::Value;
      lowered.locals.push_back({param.name, local_type, true,
                                param_is_const(param.mode), param.span, by_ref,
                                stored_mode});
      lowered.params.push_back(local);
    }

    // Overloads are distinguished by parameter types and modes; an identical signature is
    // still a duplicate declaration within one unit (S06.3.R01.1). Declarations in other
    // units are separate scopes (S15.5.R01): importing two same-signature functions makes
    // unqualified calls ambiguous, and unit qualifiers still disambiguate.
    if (!lowered.is_extern) {
      for (const FunctionSymbol& symbol : function_symbols_[function->name]) {
        if (symbol.id.valid() && symbol.id.value() >= unit_.functions.size()) continue;
        if (symbol.unit != current_unit_) continue;
        const hir::HirFunction& existing = unit_.function(symbol.id);
        if (!existing.is_extern && same_mulan_signature(lowered, existing)) {
          error(function->span, DiagId::SemaDuplicateName,
                "duplicate function '" + name + "'");
          break;
        }
      }
    }

    if (name == "main" && !function->is_extern && !function->is_export) {
      // S06.6.R01: `int main()` or `int main(int argc, char** argv)`.
      if (lowered.return_type != types_.int_type()) {
        error(function->span, DiagId::SemaTypeMismatch, "`main` must return `int`");
      }
      if (!function->params.empty() && function->params.size() != 2) {
        error(function->span, DiagId::SemaArgumentCount,
              "`main` must have either no parameters or exactly 2");
      } else if (function->params.size() == 2) {
        const TypeId first = function->params[0].type != nullptr
                                 ? lower_type(*function->params[0].type)
                                 : types_.error_type();
        const TypeId second = function->params[1].type != nullptr
                                  ? lower_type(*function->params[1].type)
                                  : types_.error_type();
        if (first != types_.int_type()) {
          error(function->params[0].span, DiagId::SemaTypeMismatch,
                "`main`'s first parameter must be `int`");
        }
        const bool argv_ok =
            types_.is_pointer(second) && types_.is_pointer(types_.info(second).element) &&
            types_.info(types_.info(second).element).element == types_.char_type();
        if (!argv_ok) {
          error(function->params[1].span, DiagId::SemaTypeMismatch,
                "`main`'s second parameter must be `char**`");
        }
      }
    }

    if (function->is_extern || function->is_export) {
      
      if (!c_abi_compatible(lowered.return_type)) {
        if (type_contains_safe_function_pointer(lowered.return_type)) {
          error(function->span, DiagId::CAbiType,
                "extern/export return type is not C-compatible: C function pointer types "
                "must be declared 'unsafe (...)' (S17.3.R01.8)");
        } else {
          error(function->span, DiagId::SemaTypeMismatch,
                "extern return type is not C-compatible");
        }
      }
      for (LocalId param : lowered.params) {
        if (!c_abi_compatible(lowered.locals[param.value()].type)) {
          if (type_contains_safe_function_pointer(lowered.locals[param.value()].type)) {
            error(function->span, DiagId::CAbiType,
                  "extern/export parameter type is not C-compatible: C function pointer "
                  "types must be declared 'unsafe (...)' (S17.3.R01.8)");
          } else {
            error(function->span, DiagId::SemaTypeMismatch,
                  "extern parameter type is not C-compatible");
          }
        }
      }
      if (function->is_export) {
        if (function->body == nullptr) {
          error(function->span, DiagId::SemaUnsupported,
                "an export function requires a body");
        }
        const auto catches_exception_at_boundary = [&](const ast::BlockStmt* body) {
          if (body == nullptr || body->stmts.size() != 1 || body->stmts[0] == nullptr ||
              body->stmts[0]->kind != ast::NodeKind::TryStmt) {
            return false;
          }
          const auto& boundary = static_cast<const ast::TryStmt&>(*body->stmts[0]);
          bool catches_exception = false;
          for (const ast::CatchClause& clause : boundary.catches) {
            if (clause.type == nullptr ||
                clause.type->kind != ast::NodeKind::NamedType) {
              continue;
            }
            const std::string_view root = interner_.view(
                static_cast<const ast::NamedType&>(*clause.type).name);
            catches_exception = catches_exception || root == "Exception";
          }
          return catches_exception;
        };
        if (!function->is_noexcept && !catches_exception_at_boundary(function->body)) {
          error(function->span, DiagId::SemaUnsupported,
                "export function must be noexcept or catch Exception at its boundary");
        }
      }
    }

    if (lowered.returns_ref) {
      for (LocalId param : lowered.params) {
        if (lowered.locals[param.value()].mode == hir::ParamMode::Move) {
          error(function->span, DiagId::RefReturnMoveRef,
                "a ref-returning function cannot have a move parameter");
          break;
        }
      }
    }
    const bool defaults_ok = validate_default_arguments(
        function->params, !function->is_extern && !function->is_export, function->span);
    const FuncId id = unit_.add_function(std::move(apply_returns_ref(lowered)));
    if (name == "main" && current_unit_ == entry_unit_ && !function->is_extern &&
        !function->is_export) {
      entry_main_ = id;
    }
    if (function->is_builtin) {
      (void)validate_builtin_function(*function, unit_.function(id), current_unit_, visibility,
                                      id);
    }
    if (defaults_ok) store_default_arguments(id, function->params, 0);
    if (!duplicate) {
      function_symbols_[function->name].push_back({id, current_unit_, visibility});
    }
    if (function->body != nullptr) {
      bodies_.push_back(
          {id, function, nullptr, TypeId{}, LocalId{}, false, current_unit_, {}, {}, false, {}});
    }
    }

    // Methods become ordinary unit functions whose first parameter is `this: T*` (or the
    // class handle). Declared methods and `extend T { ... }` methods share this one path.
    struct MethodEntry {
      TypeId owner;
      const ast::FuncDecl* method;
      std::uint32_t unit;
      bool is_extension;
      ast::Visibility extension_visibility = ast::Visibility::None;
    };
    std::vector<MethodEntry> method_entries;
    for (const ast::StructDecl* declaration : programs_[unit]->structs) {
      std::optional<TypeId> owner;
      if (const auto found = type_symbols_.find(declaration->name);
          found != type_symbols_.end()) {
        for (const TypeSymbol& symbol : found->second) {
          if (symbol.unit == current_unit_) owner = symbol.type;
        }
      }
      if (!owner.has_value()) continue;
      for (const ast::FuncDecl* method : declaration->methods) {
        method_entries.push_back({*owner, method, current_unit_, false,
                                  ast::Visibility::None});
      }
    }
    for (const auto& [owner_value, methods] : extension_methods_) {
      for (const ExtensionMethod& method : methods) {
        if (method.unit != static_cast<std::uint32_t>(unit)) continue;
        method_entries.push_back({TypeId{owner_value}, method.declaration, method.unit,
                                  true, method.visibility});
      }
    }

    for (const MethodEntry& entry : method_entries) {
      current_unit_ = entry.unit;
      const TypeId owner_type = entry.owner;
      const ast::FuncDecl* method = entry.method;
      const std::string owner_name(types_.name(owner_type));
      // S03.2.R? : a method and a field of the same type cannot share a name.
      if (!method->is_constructor && !method->is_destructor && !method->is_operator) {
        const std::string_view method_name = interner_.view(method->name);
        bool conflict = false;
        for (const StructField& field : types_.info(owner_type).fields) {
          if (field.name == method_name) {
            conflict = true;
            break;
          }
        }
        if (!conflict &&
            find_promoted_field(owner_type, method_name).has_value()) {
          // An anonymous union promotes its members to fields of the container.
          conflict = true;
        }
        if (conflict) {
          error(method->span, DiagId::SemaDuplicateName,
                "method '" + std::string(method_name) + "' in '" + owner_name +
                    "' has the same name as a field");
        }
      }
      const TypeId this_base =
          method->is_const_method ? types_.const_type(owner_type) : owner_type;
      const TypeId this_type =
          types_.is_class(owner_type) ? this_base : types_.pointer_to(this_base);
      const bool copy_ctor = method->is_copy_constructor;
      const bool move_ctor = method->is_move_constructor;
      const bool copy_assign = method->is_copy_assignment;
      const bool move_assign = method->is_move_assignment;
      const bool lifecycle_hook = copy_ctor || move_ctor || copy_assign || move_assign;
      const bool is_operator = method->is_operator;
      const bool is_static = method->is_static_method;
      if (method->is_move_method) {
        if (is_static || method->is_const_method || method->returns_ref ||
            lifecycle_hook || method->is_constructor || method->is_destructor ||
            is_operator) {
          error(method->span, DiagId::SemaUnsupported,
                "a move receiver is only allowed on a non-static, non-const value method");
          continue;
        }
        if (types_.is_class(owner_type)) {
          error(method->span, DiagId::SemaUnsupported,
                "a move receiver is only allowed on a struct or variant");
          continue;
        }
      }
      if (method->is_implicit) {
        const TypeId owner_base = types_.unqualified(owner_type);
        bool invalid = false;
        if (!method->is_constructor) {
          error(method->span, DiagId::SemaUnsupported,
                "'implicit' applies only to constructors");
          invalid = true;
        } else if (copy_ctor || move_ctor) {
          error(method->span, DiagId::SemaUnsupported,
                "copy/move constructors cannot be declared 'implicit'");
          invalid = true;
        } else if ((!types_.is_struct(owner_base) && !types_.is_class(owner_base)) ||
                   types_.is_elements(owner_base)) {
          error(method->span, DiagId::SemaUnsupported,
                "'implicit' constructors are only supported on structs and classes");
          invalid = true;
        } else if (method->params.size() != 1) {
          error(method->span, DiagId::SemaArgumentCount,
                "an 'implicit' constructor must take exactly one parameter");
          invalid = true;
        } else if (method->params[0].mode != ast::ParamMode::Value &&
                   method->params[0].mode != ast::ParamMode::ConstRef) {
          error(method->span, DiagId::SemaTypeMismatch,
                "an 'implicit' constructor parameter must be by value or 'const ref'");
          invalid = true;
        }
        if (invalid) continue;
      }
      if (is_static && is_operator) {
        lower_static_operator(method, owner_type, entry.unit, {});
        continue;
      }
      if (is_static &&
          (lifecycle_hook || method->is_constructor || method->is_destructor)) {
        error(method->span, DiagId::SemaUnsupported,
              "constructors, destructors, and lifecycle hooks cannot be static");
        continue;
      }
      const std::string op_symbol =
          is_operator ? std::string(interner_.view(method->operator_symbol)) : std::string();
      const std::uint64_t key =
          method_key(owner_type, is_operator ? method->operator_symbol : method->name);
      std::string display;
      if (copy_ctor) {
        display = owner_name + ".__copy_ctor";
      } else if (move_ctor) {
        display = owner_name + ".__move_ctor";
      } else if (copy_assign) {
        display = owner_name + ".__copy_assign";
      } else if (move_assign) {
        display = owner_name + ".__move_assign";
      } else if (is_operator) {
        const std::uint32_t ordinal = operator_counts_[key]++;
        display = owner_name + ".__op_" + operator_tag(op_symbol) + "_" +
                  std::to_string(ordinal);
      } else if (method->is_constructor) {
        display = owner_name + ".__ctor";
      } else if (method->is_destructor) {
        display = owner_name + ".__dtor";
      } else {
        display = owner_name + "." + std::string(interner_.view(method->name));
      }

      if (!method->type_params.empty()) {
        if (lifecycle_hook || is_operator) {
          error(method->span, DiagId::SemaUnsupported,
                "lifecycle hooks and operators cannot be generic");
          continue;
        }
        if (method->is_constructor || method->is_destructor) {
          error(method->span, DiagId::SemaUnsupported,
                "constructors and destructors cannot be generic");
          continue;
        }
        if (const auto existing = generic_methods_.find(key);
            existing != generic_methods_.end()) {
          const GenericMethodDecl& primary = existing->second;
          if (!entry.is_extension && !primary.is_extension) {
            if (primary.declaration->is_static_method != method->is_static_method) {
              error(method->span, DiagId::SemaDuplicateName,
                    "static and instance generic methods cannot share the name '" +
                        std::string(interner_.view(method->name)) + "'");
              continue;
            }
            const auto same_decl = [&](const GenericMethodDecl& candidate) {
              if (candidate.declaration == nullptr) return false;
              return same_generic_signature(*candidate.declaration, *method) &&
                     same_constraint_list(candidate.declaration->type_constraints,
                                          method->type_constraints) &&
                     same_outer_constraint_list(candidate.declaration->outer_constraints,
                                                method->outer_constraints);
            };
            bool duplicate = same_decl(primary);
            if (!duplicate) {
              if (const auto extras = extra_generic_methods_.find(key);
                  extras != extra_generic_methods_.end()) {
                for (const GenericMethodDecl& candidate : extras->second) {
                  if (candidate.unit == current_unit_ && same_decl(candidate)) {
                    duplicate = true;
                    break;
                  }
                }
              }
            }
            if (duplicate) {
              error(method->span, DiagId::SemaDuplicateName,
                    "duplicate generic method '" + display + "'");
              continue;
            }
            const std::uint32_t ordinal = static_cast<std::uint32_t>(
                extra_generic_methods_[key].size()) + 1;
            extra_generic_methods_[key].push_back(GenericMethodDecl{
                method, current_unit_, owner_type, false, {}, ordinal, {}});
            continue;
          }
          const auto same_constraints = [&](const ast::FuncDecl& left,
                                            const ast::FuncDecl& right) {
            return same_constraint_list(left.type_constraints, right.type_constraints) &&
                   same_outer_constraint_list(left.outer_constraints,
                                              right.outer_constraints);
          };
          const auto same_decl = [&](const GenericMethodDecl& candidate,
                                     bool require_same_unit) {
            if (candidate.declaration == nullptr) return false;
            if (require_same_unit && candidate.unit != entry.unit) return false;
            return same_generic_signature(*candidate.declaration, *method) &&
                   same_constraints(*candidate.declaration, *method);
          };
          bool duplicate = false;
          if (!entry.is_extension || !primary.is_extension ||
              primary.unit == entry.unit) {
            duplicate = same_decl(primary, true);
          }
          if (!duplicate && entry.is_extension) {
            if (const auto extras = extra_generic_extension_methods_.find(key);
                extras != extra_generic_extension_methods_.end()) {
              for (const GenericMethodDecl& candidate : extras->second) {
                if (same_decl(candidate, true)) {
                  duplicate = true;
                  break;
                }
              }
            }
          }
          if (!duplicate && !entry.is_extension) {
            if (const auto extras = extra_generic_methods_.find(key);
                extras != extra_generic_methods_.end()) {
              for (const GenericMethodDecl& candidate : extras->second) {
                if (same_decl(candidate, true)) {
                  duplicate = true;
                  break;
                }
              }
            }
          }
          if (duplicate) {
            error(method->span, DiagId::SemaDuplicateName,
                  "duplicate generic method '" + display + "'");
            continue;
          }
          if (primary.is_extension) {
            extra_generic_extension_methods_[key].push_back(
                GenericMethodDecl{method, entry.unit, owner_type, true, {}, 0, {}});
          } else {
            const std::uint32_t ordinal = static_cast<std::uint32_t>(
                extra_generic_methods_[key].size()) + 1;
            extra_generic_methods_[key].push_back(GenericMethodDecl{
                method, current_unit_, owner_type, false, {}, ordinal, {}});
          }
          continue;
        }
        generic_methods_.emplace(
            key, GenericMethodDecl{method, current_unit_, owner_type,
                                   entry.is_extension, {}, 0, {}});
        continue;
      }

      hir::HirFunction lowered;
      lowered.name = interner_.intern(display);
      if (method->is_destructor) {
        if (dtor_ids_.contains(owner_type.value())) {
          error(method->span, DiagId::SemaDuplicateName,
                "duplicate destructor for '" + owner_name + "'");
          continue;
        }
        lowered.return_type = types_.void_type();
      } else if (method->is_constructor) {
        lowered.return_type = types_.void_type();
      } else if (copy_assign || move_assign) {
        lowered.return_type = types_.void_type();
      } else if (is_operator) {
        lowered.return_type =
            method->return_type ? lower_type(*method->return_type) : types_.error_type();
        lowered.returns_ref = method->returns_ref;
        lowered.returns_const_ref = method->returns_const_ref;
        check_ref_return_type(lowered, method->span);
        lowered.is_noexcept = method->is_noexcept;
        lowered.is_const_method = method->is_const_method;
        lowered.is_operator = true;
        lowered.operator_symbol = method->operator_symbol;
      } else {
        if (is_static) {
          if (method_ids_.contains(key)) {
            error(method->span, DiagId::SemaDuplicateName,
                  "duplicate method '" + display + "'");
            continue;
          }
          if (static_method_ids_.contains(key) &&
              same_method_signature(*method, unit_.function(static_method_ids_.at(key)),
                                    true)) {
            error(method->span, DiagId::SemaDuplicateName,
                  "duplicate method '" + display + "'");
            continue;
          }
        } else if (static_method_ids_.contains(key)) {
          error(method->span, DiagId::SemaDuplicateName,
                "duplicate method '" + display + "'");
          continue;
        } else if (method_ids_.contains(key)) {
          if (!entry.is_extension || !is_extension_method(key)) {
            if (same_method_signature(*method, unit_.function(method_ids_.at(key)),
                                      false)) {
              error(method->span, DiagId::SemaDuplicateName,
                    "duplicate method '" + display + "'");
              continue;
            }
            // A member name can overload only with another member, not with an extension.
            if (entry.is_extension || is_extension_method(key)) {
              error(method->span, DiagId::SemaDuplicateName,
                    "duplicate method '" + display + "'");
              continue;
            }
          } else if (extension_method_units_.at(key) == entry.unit) {
            error(method->span, DiagId::SemaDuplicateName,
                  "duplicate method '" + display + "'");
            continue;
          }
        }
        lowered.return_type =
            method->return_type ? lower_type(*method->return_type) : types_.error_type();
        lowered.returns_ref = method->returns_ref;
        lowered.returns_const_ref = method->returns_const_ref;
        check_ref_return_type(lowered, method->span);
        lowered.is_noexcept = method->is_noexcept;
        lowered.is_unsafe = method->is_unsafe;
        lowered.is_const_method = method->is_const_method;
        lowered.is_move_method = method->is_move_method;
        lowered.is_static_method = is_static;
      }
      if (types_.is_elements(lowered.return_type)) {
        error(method->span, DiagId::SemaTypeMismatch,
              "'Elements<T>' is a borrowed view and cannot be returned");
      }
      // Extension blocks are lowered through this same path; keep the flag so the `lock`
      // position check (S08.3.R06) can reject `extend T { ... }` methods.
      lowered.is_extension = entry.is_extension;

      const LocalId this_local = is_static ? LocalId{} : LocalId{0};
      if (!is_static) {
        lowered.locals.push_back(
            {interner_.intern("this"), this_type, true, false, method->span, false});
        lowered.params.push_back(this_local);
      }

      std::unordered_map<InternedString, bool> seen_params;
      for (const ast::Param& param : method->params) {
        TypeId type = param.type ? lower_type(*param.type) : types_.error_type();
        if (types_.is_void(type)) {
          error(param.span, DiagId::SemaVoidValue, "parameter cannot have type 'void'");
          type = types_.error_type();
        }
        if (!param.name.valid()) continue;
        if (!seen_params.emplace(param.name, true).second) {
          error(param.span, DiagId::SemaDuplicateName,
                "duplicate parameter '" + std::string(interner_.view(param.name)) + "'");
          continue;
        }
        const LocalId local{static_cast<std::uint32_t>(lowered.locals.size())};
        const bool by_ref =
            param.mode == ast::ParamMode::Ref ||
            param.mode == ast::ParamMode::ConstRef ||
            param.mode == ast::ParamMode::Move;
        const TypeId local_type = by_ref ? types_.pointer_to(type) : type;
        const hir::ParamMode stored_mode =
            by_ref || lifecycle_hook || param.mode == ast::ParamMode::Move
                ? param_mode(param.mode)
                : hir::ParamMode::Value;
        lowered.locals.push_back({param.name, local_type, true,
                                  param_is_const(param.mode), param.span,
                                  by_ref, stored_mode});
        lowered.params.push_back(local);
      }

      if (lifecycle_hook) {
        if (types_.is_class(owner_type)) {
          error(method->span, DiagId::SemaUnsupported,
                "lifecycle hooks are only supported on structs");
        }
        const bool is_ctor = copy_ctor || move_ctor;
        const hir::ParamMode expected_mode =
            (copy_ctor || copy_assign) ? hir::ParamMode::ConstRef : hir::ParamMode::Move;
        const hir::ParamMode actual_mode =
            lowered.params.size() > 1
                ? lowered.locals[lowered.params[1].value()].mode
                : hir::ParamMode::Value;
        const TypeId parameter_type = lowered.params.size() > 1
                                       ? lowered.locals[lowered.params[1].value()].type
                                       : types_.error_type();
        const bool parameter_by_ref =
            lowered.params.size() > 1 &&
            lowered.locals[lowered.params[1].value()].is_ref;
        const TypeId actual_type =
            parameter_by_ref && types_.is_pointer(parameter_type)
                ? types_.info(parameter_type).element
                : parameter_type;
        if (method->params.size() != 1 || actual_type != owner_type ||
            actual_mode != expected_mode) {
          error(method->span, DiagId::SemaTypeMismatch,
                std::string(is_ctor ? "a copy/move constructor" : "an assignment operator") +
                    " must take a single '" + owner_name +
                    "' parameter by " + (expected_mode == hir::ParamMode::Move ? "move" : "const ref"));
        }
        if (!is_ctor && method->return_type != nullptr &&
            !types_.is_void(lower_type(*method->return_type))) {
          error(method->span, DiagId::SemaTypeMismatch,
                "an assignment operator must return void");
        }
        auto& hooks = copy_ctor   ? copy_ctor_ids_
                      : move_ctor ? move_ctor_ids_
                      : copy_assign ? copy_assign_ids_
                                    : move_assign_ids_;
        if (hooks.contains(owner_type.value())) {
          error(method->span, DiagId::SemaDuplicateName,
                "duplicate lifecycle hook for '" + owner_name + "'");
        }
      }

      if (is_operator && !lifecycle_hook) {
        const std::size_t operand_count = lowered.params.size() - 1;
        const auto operand = [&](std::size_t i) -> const hir::HirLocal& {
          return lowered.locals[lowered.params[i + 1].value()];
        };
        const auto value_or_const_ref = [&](std::size_t i) {
          const hir::ParamMode mode = operand(i).mode;
          return mode == hir::ParamMode::Value || mode == hir::ParamMode::Const ||
                 mode == hir::ParamMode::ConstRef;
        };
        const bool unary =
            op_symbol == "~" ||
            ((op_symbol == "+" || op_symbol == "-") && operand_count == 0);
        const bool compare = op_symbol == "==" || op_symbol == "!=" ||
                             op_symbol == "<" || op_symbol == "<=" ||
                             op_symbol == ">" || op_symbol == ">=";
        const bool compound = op_symbol == "+=" || op_symbol == "-=" ||
                              op_symbol == "*=" || op_symbol == "/=" ||
                              op_symbol == "%=" || op_symbol == "&=" ||
                              op_symbol == "|=" || op_symbol == "^=" ||
                              op_symbol == "<<=" || op_symbol == ">>=";
        const bool binary = op_symbol == "+" || op_symbol == "-" ||
                            op_symbol == "*" || op_symbol == "/" ||
                            op_symbol == "%" || op_symbol == "&" ||
                            op_symbol == "|" || op_symbol == "^" ||
                            op_symbol == "<<" || op_symbol == ">>";
        const bool index = op_symbol == "[]";
        if (op_symbol == "=") {
          error(method->span, DiagId::SemaUnsupported,
                "operator= is reserved for copy/move lifecycle hooks");
        } else if (index) {
          if (operand_count < 1 || operand_count > 3) {
            error(method->span, DiagId::SemaArgumentCount,
                  "operator[] takes one to three operands");
          }
          if (types_.is_void(lowered.return_type)) {
            error(method->span, DiagId::SemaTypeMismatch,
                  "operator[] must return a value");
          }
        } else if (unary) {
          if (operand_count != 0) {
            error(method->span, DiagId::SemaArgumentCount,
                  "unary operator '" + op_symbol + "' takes no operand");
          }
          if (!lowered.is_const_method) {
            error(method->span, DiagId::SemaTypeMismatch,
                  "unary operator '" + op_symbol + "' must be const");
          }
          if (types_.is_void(lowered.return_type)) {
            error(method->span, DiagId::SemaTypeMismatch,
                  "unary operator '" + op_symbol + "' must return a value");
          }
        } else if (binary || compare) {
          if (operand_count != 1) {
            error(method->span, DiagId::SemaArgumentCount,
                  "binary operator '" + op_symbol + "' takes one operand");
          } else if (!value_or_const_ref(0)) {
            error(method->span, DiagId::SemaTypeMismatch,
                  "operator operands must be by value or const ref");
          }
          if (!lowered.is_const_method) {
            error(method->span, DiagId::SemaTypeMismatch,
                  "binary operator '" + op_symbol + "' must be const");
          }
          if (compare && !types_.is_bool(lowered.return_type)) {
            error(method->span, DiagId::SemaTypeMismatch,
                  "comparison operator '" + op_symbol + "' must return bool");
          } else if (!compare && types_.is_void(lowered.return_type)) {
            error(method->span, DiagId::SemaTypeMismatch,
                  "binary operator '" + op_symbol + "' must return a value");
          }
        } else if (compound) {
          if (operand_count != 1) {
            error(method->span, DiagId::SemaArgumentCount,
                  "compound assignment '" + op_symbol + "' takes one operand");
          } else if (!value_or_const_ref(0)) {
            error(method->span, DiagId::SemaTypeMismatch,
                  "operator operands must be by value or const ref");
          }
          if (lowered.is_const_method) {
            error(method->span, DiagId::SemaTypeMismatch,
                  "compound assignment '" + op_symbol + "' must not be const");
          }
          if (!types_.is_void(lowered.return_type)) {
            error(method->span, DiagId::SemaTypeMismatch,
                  "compound assignment '" + op_symbol + "' must return void");
          }
        } else {
          error(method->span, DiagId::SemaUnsupported,
                "operator '" + op_symbol + "' is not supported");
        }

        for (FuncId existing : operator_ids_[key]) {
          const hir::HirFunction& other = unit_.function(existing);
          if (other.params.size() != lowered.params.size()) continue;
          if (op_symbol == "[]" && lowered.is_const_method != other.is_const_method) {
            continue;  // S11.3.R01.3: const/mutable dual view protocol
          }
          bool same = true;
          for (std::size_t p = 1; p < lowered.params.size(); ++p) {
            const hir::HirLocal& mine = lowered.locals[lowered.params[p].value()];
            const hir::HirLocal& theirs = other.locals[other.params[p].value()];
            if (mine.type != theirs.type || mine.mode != theirs.mode) {
              same = false;
              break;
            }
          }
          if (same) {
            error(method->span, DiagId::SemaDuplicateName,
                  "duplicate operator '" + op_symbol + "' for '" + owner_name + "'");
            break;
          }
        }
      }

      bool duplicate_constructor = false;
      if (method->is_constructor && !(copy_ctor || move_ctor)) {
        const auto source_referent = [&](const hir::HirLocal& local) {
          return local.is_ref && types_.is_pointer(local.type)
                     ? types_.info(local.type).element
                     : local.type;
        };
        for (FuncId existing : ctor_lists_[owner_type.value()]) {
          const hir::HirFunction& other = unit_.function(existing);
          if (method->is_implicit && other.is_implicit &&
              lowered.params.size() == 2 && other.params.size() == 2) {
            const TypeId mine =
                source_referent(lowered.locals[lowered.params[1].value()]);
            const TypeId theirs =
                source_referent(other.locals[other.params[1].value()]);
            if (types_.unqualified(mine) == types_.unqualified(theirs)) {
              duplicate_constructor = true;
              break;
            }
          }
          if (other.params.size() != lowered.params.size()) continue;
          bool same = true;
          for (std::size_t p = 0; p < lowered.params.size(); ++p) {
            if (other.locals[other.params[p].value()].type !=
                lowered.locals[lowered.params[p].value()].type) {
              same = false;
              break;
            }
          }
          if (same) duplicate_constructor = true;
        }
        if (duplicate_constructor) {
          error(method->span, DiagId::SemaDuplicateName,
                "duplicate constructor for '" + owner_name + "'");
          continue;
        }
      }

      lowered.is_noexcept = method->is_noexcept || method->is_destructor;
      lowered.is_class_method = !is_static && types_.is_class(owner_type);
      lowered.is_destructor = method->is_destructor;
      lowered.method_owner = owner_type;
      lowered.is_constructor = method->is_constructor;
      lowered.is_implicit = method->is_implicit;
      if (method->is_constructor) lowered.constructor_owner = owner_type;
      if (lowered.is_const_method && lowered.returns_ref &&
          !lowered.returns_const_ref) {
        error(method->span, DiagId::SemaConstAssignment,
              "a const method must return a const ref, not a mutable ref");
      }
      const bool defaults_allowed = !method->is_constructor &&
                                    !method->is_destructor && !lifecycle_hook &&
                                    !is_operator;
      const bool defaults_ok = validate_default_arguments(
          method->params, defaults_allowed, method->span);
      if (lowered.returns_ref) {
        for (LocalId param : lowered.params) {
          if (param.value() == 0) continue;  // implicit this
          if (lowered.locals[param.value()].mode == hir::ParamMode::Move) {
            error(method->span, DiagId::RefReturnMoveRef,
                  "a ref-returning method cannot have a move parameter");
            break;
          }
        }
      }
      const FuncId id = unit_.add_function(std::move(apply_returns_ref(lowered)));
      register_method_constraints(id, method->outer_constraints, entry.unit, {});
      if (entry.is_extension) record_extension_function(id, method);
      if (defaults_ok && defaults_allowed) {
        store_default_arguments(id, method->params, is_static ? 0 : 1);
      }
      if (method->is_destructor) {
        dtor_ids_.emplace(owner_type.value(), id);
      } else if (copy_ctor || move_ctor) {
        (copy_ctor ? copy_ctor_ids_ : move_ctor_ids_).emplace(owner_type.value(), id);
        constructor_functions_.insert(id.value());
        ctor_private_by_id_[id.value()] = method->is_private;
      } else if (copy_assign || move_assign) {
        (copy_assign ? copy_assign_ids_ : move_assign_ids_).emplace(owner_type.value(), id);
      } else if (is_operator) {
        operator_ids_[key].push_back(id);
        operator_types_.insert(owner_type.value());
      } else if (method->is_constructor) {
        ctor_lists_[owner_type.value()].push_back(id);
        constructor_functions_.insert(id.value());
        ctor_private_by_id_[id.value()] = method->is_private;
        ctor_ids_.emplace(owner_type.value(), id);
        ctor_private_.emplace(owner_type.value(), method->is_private);
      } else {
        if (is_static) {
          if (!static_method_ids_.contains(key)) {
            static_method_ids_.emplace(key, id);
            static_method_private_.emplace(key, method->is_private);
          } else {
            static_method_overloads_[key].push_back(id);
          }
        } else if (method_ids_.contains(key)) {
          extra_extension_methods_[key].push_back({id, entry.unit});
        } else {
          method_ids_.emplace(key, id);
          method_private_.emplace(key, method->is_private);
          if (entry.is_extension) extension_method_units_.emplace(key, entry.unit);
        }
      }
      if (method->body != nullptr && method_constraints_hold(id)) {
        bodies_.push_back(
            {id, method, nullptr, owner_type, this_local, method->is_const_method,
             current_unit_, {}, {}, is_static, {}});
      }
    }
  }
}
}  // namespace muc
