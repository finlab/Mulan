// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      HirBuilder construction, the pass driver, and visibility/signature-closure helpers
// not:       passes and per-feature lowering (see the other builder files)
// pass:      sema → hir
// concept:   HIR builder driver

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
#include "config/compiler_limits.hpp"
#include "hir/hir_references.hpp"
#include "load/unit_loader.hpp"
#include "source/unit_name.hpp"

namespace muc {

using namespace hir_detail;

HirBuilder::HirBuilder(const ast::Program& program, const SourceManager& sources,
                       StringInterner& interner, TypeTable& types, DiagnosticSink& diag,
                       std::uint32_t max_nesting)
    : HirBuilder(std::vector<const ast::Program*>{&program}, {}, sources, interner, types,
                 diag, false, max_nesting) {}

HirBuilder::HirBuilder(std::vector<const ast::Program*> programs,
                       std::vector<std::vector<std::size_t>> uses, const SourceManager& sources,
                       StringInterner& interner, TypeTable& types, DiagnosticSink& diag,
                       bool single_threaded, std::uint32_t max_nesting,
                       std::vector<std::uint32_t> lazy_bodies_units,
                       std::optional<std::uint32_t> entry_unit,
                       std::vector<std::vector<std::pair<std::string, std::size_t>>> use_aliases)
    : max_nesting_(max_nesting == 0 ? 1 : max_nesting),
      programs_(std::move(programs)),
      uses_(std::move(uses)),
      entry_unit_(entry_unit && *entry_unit < programs_.size()
                      ? *entry_unit
                      : (programs_.empty() ? 0
                                           : static_cast<std::uint32_t>(programs_.size() - 1))),
      single_threaded_(single_threaded),
      sources_(sources),
      interner_(interner),
      types_(types),
      diag_(diag),
      lazy_bodies_units_(std::move(lazy_bodies_units)) {
  uses_.resize(programs_.size());
  unit_aliases_.resize(programs_.size());
  imported_unit_names_.resize(programs_.size());
  for (std::size_t i = 0; i < programs_.size(); ++i) {
    if (!programs_[i]->unit_name.empty()) {
      unit_by_name_.emplace(programs_[i]->unit_name, static_cast<std::uint32_t>(i));
    }
  }
  for (std::size_t i = 0; i < programs_.size(); ++i) {
    std::vector<std::string>& imported = imported_unit_names_[i];
    if (!programs_[i]->unit_name.empty()) imported.push_back(programs_[i]->unit_name);
    for (const std::size_t used : uses_[i]) {
      if (used >= programs_.size() || programs_[used] == nullptr) continue;
      const std::string& name = programs_[used]->unit_name;
      if (!name.empty() && std::find(imported.begin(), imported.end(), name) ==
                               imported.end()) {
        imported.push_back(name);
      }
    }
    if (i < use_aliases.size()) {
      for (const auto& [alias, target] : use_aliases[i]) {
        if (target >= programs_.size() || programs_[target] == nullptr) continue;
        unit_aliases_[i].emplace_back(alias, programs_[target]->unit_name);
      }
    }
  }
}

HirBuilder::UnitPrefixResolution HirBuilder::resolve_unit_prefix(
    std::string_view prefix) const {
  UnitPrefixResolution result;
  if (current_unit_ >= programs_.size() || programs_[current_unit_] == nullptr) {
    return result;
  }
  const auto resolved = unit_name::resolve_qualifier(
      prefix, unit_aliases_[current_unit_], imported_unit_names_[current_unit_]);
  if (resolved.kind == unit_name::QualifierResolution::Kind::Unique) {
    const auto found = unit_by_name_.find(resolved.targets.front());
    if (found == unit_by_name_.end()) return result;
    result.unit = found->second;
    result.full_name = resolved.targets.front();
    if (programs_[result.unit]->unit_visibility == ast::Visibility::Private &&
        result.unit != current_unit_) {
      result.status = UnitPrefixResolution::Status::Private;
      return result;
    }
    result.status = UnitPrefixResolution::Status::Found;
    return result;
  }
  if (resolved.kind == unit_name::QualifierResolution::Kind::Ambiguous) {
    result.status = UnitPrefixResolution::Status::Ambiguous;
    result.candidates = resolved.targets;
    return result;
  }
  std::vector<std::string> loaded;
  loaded.reserve(unit_by_name_.size());
  for (const auto& [name, index] : unit_by_name_) {
    (void)index;
    loaded.push_back(name);
  }
  const auto unimported = unit_name::resolve_qualifier(prefix, {}, loaded);
  if (unimported.kind != unit_name::QualifierResolution::Kind::NotFound) {
    result.status = UnitPrefixResolution::Status::NotImported;
    result.candidates = unimported.targets;
  }
  return result;
}

void HirBuilder::report_unit_prefix_error(const UnitPrefixResolution& resolution,
                                          std::string_view prefix, Span span,
                                          std::optional<DiagId> not_unit_id) {
  const auto candidates_text = [&]() {
    std::string text;
    for (std::size_t i = 0; i < resolution.candidates.size(); ++i) {
      if (i > 0) text += ", ";
      text += "'" + resolution.candidates[i] + "'";
    }
    return text;
  };
  switch (resolution.status) {
    case UnitPrefixResolution::Status::Ambiguous:
      error(span, DiagId::SemaUnknownName,
            "ambiguous unit qualifier '" + std::string(prefix) + "': matches " +
                candidates_text() +
                "; write a longer unit suffix or the full unit name");
      return;
    case UnitPrefixResolution::Status::NotImported:
      if (resolution.candidates.size() == 1) {
        error(span, DiagId::SemaUnknownName,
              "unit '" + resolution.candidates.front() + "' is not imported; add 'use " +
                  resolution.candidates.front() + ";'");
      } else {
        error(span, DiagId::SemaUnknownName,
              "unit qualifier '" + std::string(prefix) + "' is not imported; matches " +
                  candidates_text() + "; add a 'use' for the intended unit");
      }
      return;
    case UnitPrefixResolution::Status::Private:
      error(span, DiagId::SemaUnknownName,
            "private unit '" + resolution.full_name + "' is not accessible");
      return;
    case UnitPrefixResolution::Status::NotUnit:
      if (not_unit_id.has_value()) {
        error(span, *not_unit_id,
              "unknown unit '" + std::string(prefix) + "'");
      }
      return;
    case UnitPrefixResolution::Status::Found:
      return;
  }
}

hir::HirUnit HirBuilder::build() {
  // Bodies (and generic instantiations discovered while building them) append functions; reserve
  // up front so `current_` and other element references stay valid while building.
  unit_.functions.reserve(static_cast<std::size_t>(programs_.size()) * 512 + 1024);
  record_builtin_extensions();
  check_reserved_declarations();
  declare_aliases();
  declare_enums();
  declare_union_names();
  declare_struct_names();
  complete_prelude_string_body();
  declare_variant_names();
  declare_interfaces();
  collect_signature_closure();
  check_type_name_conflicts();
  check_type_parameter_shadowing();
  predeclare_manifest_consts();
  declare_struct_bodies();
  types_.refresh_incomplete_variants();

  declare_extensions();
  declare_extern_vars();
  declare_export_vars();
  declare_global_vars();
  declare_global_consts();
  complete_pending_enums();
  check_union_zero_hints();
  declare_functions();
  validate_pending_packed_fields();
  synthesize_default_constructors();
  validate_manual_lifecycle();
  check_conformance();
  check_public_evidence_visibility();
  declare_promotes();
  declare_unit_init_functions();
  build_bodies();
  validate_unit_init();
  unit_.entry_main = entry_main_;
  finalize_shared_classes();
  check_deferred_constraints();
  validate_para_captures();
  validate_pending_packed_fields();
  validate_generic_manual_lifecycle();
  resolve_param_escapes();
  validate_pending_packed_fields();
  for (const auto& [type, dtor] : dtor_ids_) {
    unit_.destructors.emplace(type, dtor);
  }
  const auto publish = [&](const auto& from, auto& to) {
    for (const auto& [type, function] : from) to.emplace(type, function);
  };
  publish(copy_ctor_ids_, unit_.copy_constructors);
  publish(move_ctor_ids_, unit_.move_constructors);
  publish(copy_assign_ids_, unit_.copy_assignments);
  publish(move_assign_ids_, unit_.move_assignments);
  // Derived operations are ordinary hooks to MIR (ternary copies, hook recognition).
  publish(derived_copy_ctor_ids_, unit_.copy_constructors);
  publish(derived_move_ctor_ids_, unit_.move_constructors);
  publish(derived_copy_assign_ids_, unit_.copy_assignments);
  publish(derived_move_assign_ids_, unit_.move_assignments);
  for (const auto& [key, functions] : operator_ids_) {
    unit_.operators.emplace(key, functions);
  }
  // Overloaded declarations share a source name; give each a distinct internal symbol.
  // C symbols and `main` keep their names. User-visible diagnostics and debug info keep
  // using `name`.
  std::unordered_map<InternedString, std::vector<std::uint32_t>> by_name;
  for (std::size_t i = 0; i < unit_.functions.size(); ++i) {
    const hir::HirFunction& function = unit_.functions[i];
    if (function.is_extern || function.is_export) continue;
    if (interner_.view(function.name) == "main") continue;
    by_name[function.name].push_back(static_cast<std::uint32_t>(i));
  }
  for (const auto& [name, group] : by_name) {
    if (group.size() < 2) continue;
    for (std::size_t k = 0; k < group.size(); ++k) {
      const std::string symbol =
          std::string(interner_.view(name)) + "#" + std::to_string(k);
      unit_.functions[group[k]].codegen_name = interner_.intern(symbol);
    }
  }
  return std::move(unit_);
}

void HirBuilder::hint(Span span, DiagId id, std::string message) {
  Diagnostic diagnostic = make_diagnostic(id, std::move(message));
  diagnostic.primary = span;
  diag_.report(std::move(diagnostic));
}

void HirBuilder::check_large_array_copy(TypeId type, Span span) {
  if (!types_.valid(type) || types_.kind(type) != TypeKind::Array) return;
  const std::uint64_t bytes = (types_.info(type).bits + 7) / 8;
  if (bytes <= 256) return;
  hint(span, DiagId::HintLargeArrayCopy,
       "copying a static array of " + std::to_string(bytes) +
           " bytes; pass a 'const ref' or use 'std.mem.copy_static'");
}

void HirBuilder::error(Span span, DiagId id, std::string message,
                       std::vector<std::string> notes) {
  Diagnostic diagnostic = make_diagnostic(id, std::move(message));
  diagnostic.primary = span;
  for (std::string& note : notes) diagnostic.notes.push_back(std::move(note));
  constexpr std::size_t kMaxInstanceNotes = 8;
  std::size_t appended = 0;
  for (auto it = current_instance_notes_.rbegin(); it != current_instance_notes_.rend();
       ++it) {
    if (appended == kMaxInstanceNotes) {
      diagnostic.notes.push_back("... (further instantiation frames omitted)");
      break;
    }
    diagnostic.notes.push_back(*it);
    ++appended;
  }
  diag_.report(std::move(diagnostic));
}

hir::ParamMode HirBuilder::param_mode(ast::ParamMode mode) const {
  switch (mode) {
    case ast::ParamMode::Const: return hir::ParamMode::Const;
    case ast::ParamMode::Ref: return hir::ParamMode::Ref;
    case ast::ParamMode::ConstRef: return hir::ParamMode::ConstRef;
    case ast::ParamMode::Move: return hir::ParamMode::Move;
    case ast::ParamMode::Value: break;
  }
  return hir::ParamMode::Value;
}

std::string HirBuilder::type_name(TypeId type) const {
  if (!types_.valid(type)) return "<invalid>";
  if (types_.is_function_pointer(type) || types_.is_delegate(type)) {
    const TypeInfo& info = types_.info(type);
    std::string text;
    if (info.is_unsafe) text += "unsafe ";
    if (types_.is_delegate(type)) text += "delegate ";
    text += "(";
    for (std::size_t i = 0; i < info.fields.size(); ++i) {
      if (i != 0) text += ", ";
      const CallableParamMode mode =
          i < info.param_modes.size() ? info.param_modes[i] : CallableParamMode::Value;
      if (mode == CallableParamMode::Ref) text += "ref ";
      else if (mode == CallableParamMode::ConstRef) text += "const ref ";
      text += type_name(info.fields[i].type);
    }
    text += ") => ";
    text += type_name(info.element);
    if (info.is_noexcept) text += " noexcept";
    return text;
  }
  return std::string(types_.name(type));
}

bool HirBuilder::can_see(std::uint32_t unit, ast::Visibility visibility) const {
  return can_see_from(current_unit_, unit, visibility);
}

bool HirBuilder::can_see_from(std::uint32_t consumer, std::uint32_t unit,
                              ast::Visibility visibility) const {
  if (unit == consumer) return true;
  const ast::Visibility effective =
      visibility == ast::Visibility::None ? ast::Visibility::Internal : visibility;
  if (effective == ast::Visibility::Private) return false;
  // Unit gate (S15.3.R01.4): private units gate everything; internal units gate other
  // libraries; effective visibility = min(declaration, unit gate, library).
  const ast::Program& target = *programs_[unit];
  if (target.unit_visibility == ast::Visibility::Private) return false;
  const bool same_library =
      unit_library(target.unit_name) == unit_library(programs_[consumer]->unit_name);
  if (target.unit_visibility == ast::Visibility::Internal && !same_library) return false;
  if (effective == ast::Visibility::Internal && !same_library) return false;
  for (std::size_t used : uses_[consumer]) {
    if (used == unit) return true;
  }
  return false;
}

bool HirBuilder::closure_visible(std::uint32_t consumer, std::uint32_t provider,
                                 std::string_view name) const {
  const std::string key = type_key(provider, name, ast::Visibility::Public);
  for (std::size_t used : uses_[consumer]) {
    const auto found = signature_exports_.find(static_cast<std::uint32_t>(used));
    if (found != signature_exports_.end() && found->second.contains(key)) return true;
  }
  return false;
}

void HirBuilder::collect_signature_closure() {
  const auto collect_type = [&](const ast::TypeExpr* type, std::vector<std::string>& out,
                                const auto& self) -> void {
    if (type == nullptr) return;
    switch (type->kind) {
      case ast::NodeKind::NamedType: {
        const auto& named = static_cast<const ast::NamedType&>(*type);
        if (!named.builtin) out.emplace_back(interner_.view(named.name));
        return;
      }
      case ast::NodeKind::GenericType: {
        const auto& generic = static_cast<const ast::GenericType&>(*type);
        out.emplace_back(interner_.view(generic.name));
        for (const ast::TypeExpr* argument : generic.args) self(argument, out, self);
        return;
      }
      case ast::NodeKind::FunctionType: {
        const auto& function = static_cast<const ast::FunctionType&>(*type);
        for (const ast::TypeExpr* param : function.params) self(param, out, self);
        self(function.return_type, out, self);
        return;
      }
      case ast::NodeKind::PointerType:
        self(static_cast<const ast::PointerType&>(*type).element, out, self);
        return;
      case ast::NodeKind::ArrayType:
        self(static_cast<const ast::ArrayType&>(*type).element, out, self);
        return;
      default: return;
    }
  };

  for (std::uint32_t unit = 0; unit < programs_.size(); ++unit) {
    const ast::Program& program = *programs_[unit];
    std::vector<std::string> names;
    const auto add_function = [&](const ast::FuncDecl& function) {
      if (function.is_private ||
          effective_visibility(function.visibility) == ast::Visibility::Private) {
        return;
      }
      collect_type(function.return_type, names, collect_type);
      for (const ast::Param& param : function.params) {
        collect_type(param.type, names, collect_type);
      }
    };

    for (const ast::FuncDecl* function : program.functions) add_function(*function);
    for (const ast::StructDecl* declaration : program.structs) {
      if (effective_visibility(declaration->visibility) == ast::Visibility::Private) {
        continue;
      }
      for (const ast::FieldDecl& field : declaration->fields) {
        if (!field.is_private) collect_type(field.type, names, collect_type);
      }
      for (const ast::FuncDecl* method : declaration->methods) add_function(*method);
    }
    for (const ast::InterfaceDecl* declaration : program.interfaces) {
      if (effective_visibility(declaration->visibility) == ast::Visibility::Private) {
        continue;
      }
      for (const ast::InterfaceMethodDecl& method : declaration->methods) {
        collect_type(method.return_type, names, collect_type);
        for (const ast::Param& param : method.params) {
          collect_type(param.type, names, collect_type);
        }
      }
    }
    for (const ast::TypeAliasDecl* declaration : program.type_aliases) {
      if (effective_visibility(declaration->visibility) != ast::Visibility::Private) {
        collect_type(declaration->target, names, collect_type);
      }
    }
    for (const ast::ExternVarDecl* declaration : program.extern_vars) {
      if (effective_visibility(declaration->visibility) != ast::Visibility::Private) {
        collect_type(declaration->type, names, collect_type);
      }
    }
    for (const ast::ExportVarDecl* declaration : program.export_vars) {
      if (effective_visibility(declaration->visibility) != ast::Visibility::Private) {
        collect_type(declaration->type, names, collect_type);
      }
    }
    for (const ast::GlobalVarDecl* declaration : program.global_vars) {
      if (effective_visibility(declaration->visibility) != ast::Visibility::Private) {
        collect_type(declaration->type, names, collect_type);
      }
    }
    for (const ast::GlobalConstDecl* declaration : program.global_consts) {
      if (effective_visibility(declaration->visibility) != ast::Visibility::Private) {
        collect_type(declaration->type, names, collect_type);
      }
    }

    for (const std::string& name : names) {
      if (name.empty() || name.find('.') != std::string::npos ||
          named_builtin_type(name).has_value()) {
        continue;
      }
      const auto record = [&](std::uint32_t provider, ast::Visibility visibility) {
        if (provider == unit || visibility == ast::Visibility::Private) return;
        if (!can_see_from(unit, provider, visibility)) return;
        signature_exports_[unit].insert(type_key(provider, name, ast::Visibility::Public));
      };
      if (const auto found = aliases_.find(name); found != aliases_.end()) {
        for (const AliasSymbol& symbol : found->second) record(symbol.unit, symbol.visibility);
      }
      if (const auto found = type_symbols_.find(interner_.intern(name));
          found != type_symbols_.end()) {
        for (const TypeSymbol& symbol : found->second) record(symbol.unit, symbol.visibility);
      }
      if (const auto found = generic_decls_.find(name); found != generic_decls_.end()) {
        for (const GenericDecl& generic : found->second) {
          record(generic.unit, effective_visibility(generic.declaration->visibility));
        }
      }
      if (const auto found = generic_interfaces_.find(name); found != generic_interfaces_.end()) {
        for (const GenericInterfaceDecl& generic : found->second) {
          record(generic.unit, effective_visibility(generic.declaration->visibility));
        }
      }
      if (const auto found = generic_variant_decls_.find(name);
          found != generic_variant_decls_.end()) {
        for (const GenericVariantDecl& generic : found->second) {
          record(generic.unit, effective_visibility(generic.declaration->visibility));
        }
      }
      if (const auto found = generic_union_decls_.find(name);
          found != generic_union_decls_.end()) {
        for (const GenericUnionDecl& generic : found->second) {
          record(generic.unit, effective_visibility(generic.declaration->visibility));
        }
      }
    }

    const auto rank = [](ast::Visibility visibility) {
      const ast::Visibility effective = effective_visibility(visibility);
      if (effective == ast::Visibility::Private) return 0;
      if (effective == ast::Visibility::Internal) return 1;
      return 2;
    };
    const auto check_leak = [&](const ast::TypeExpr* type, ast::Visibility decl_visibility,
                                Span span) {
      const int decl_rank = rank(decl_visibility);
      if (decl_rank <= 0 || type == nullptr) return;
      std::vector<std::string> type_names;
      collect_type(type, type_names, collect_type);
      for (const std::string& name : type_names) {
        if (name.empty() || name.find('.') != std::string::npos ||
            named_builtin_type(name).has_value()) {
          continue;
        }
        bool found_symbol = false;
        bool lower_visible = false;
        bool any_visible_ok = false;
        const auto consider = [&](std::uint32_t provider, ast::Visibility visibility) {
          if (provider != unit && !can_see_from(unit, provider, visibility)) return;
          found_symbol = true;
          if (rank(visibility) < decl_rank) lower_visible = true;
          if (rank(visibility) >= decl_rank) any_visible_ok = true;
        };
        if (const auto found = aliases_.find(name); found != aliases_.end()) {
          for (const AliasSymbol& symbol : found->second) {
            consider(symbol.unit, symbol.visibility);
          }
        }
        if (const auto found = type_symbols_.find(interner_.intern(name));
            found != type_symbols_.end()) {
          for (const TypeSymbol& symbol : found->second) {
            consider(symbol.unit, symbol.visibility);
          }
        }
        if (!found_symbol) {
          if (const auto found = generic_decls_.find(name); found != generic_decls_.end()) {
            for (const GenericDecl& generic : found->second) {
              consider(generic.unit, effective_visibility(generic.declaration->visibility));
            }
          } else if (const auto found = generic_interfaces_.find(name);
                     found != generic_interfaces_.end()) {
            for (const GenericInterfaceDecl& generic : found->second) {
              consider(generic.unit, effective_visibility(generic.declaration->visibility));
            }
          } else if (const auto found = generic_variant_decls_.find(name);
                     found != generic_variant_decls_.end()) {
            for (const GenericVariantDecl& generic : found->second) {
              consider(generic.unit, effective_visibility(generic.declaration->visibility));
            }
          } else if (const auto found = generic_union_decls_.find(name);
                     found != generic_union_decls_.end()) {
            for (const GenericUnionDecl& generic : found->second) {
              consider(generic.unit, effective_visibility(generic.declaration->visibility));
            }
          }
        }
        if (found_symbol && lower_visible && !any_visible_ok) {
          const bool is_public =
              effective_visibility(decl_visibility) == ast::Visibility::Public;
          error(span, DiagId::SignatureVisibilityLeak,
                "type '" + name + "' is less visible than this " +
                    (is_public ? "public" : "internal") + " declaration");
          return;
        }
      }
    };
    std::function<void(const ast::ConstraintExpr*, ast::Visibility, Span)> check_constraint =
        [&](const ast::ConstraintExpr* constraint, ast::Visibility visibility, Span span) {
          if (constraint == nullptr) return;
          if (constraint->kind == ast::ConstraintExpr::Kind::Atom) {
            check_leak(constraint->atom, visibility, span);
            if (rank(visibility) == 2 && constraint->atom != nullptr &&
                constraint->atom->kind == ast::NodeKind::NamedType) {
              const std::string_view constraint_name =
                  interner_.view(static_cast<const ast::NamedType&>(*constraint->atom).name);
              TypeId iface = types_.error_type();
              if (const auto found = type_symbols_.find(
                      interner_.intern(constraint_name));
                  found != type_symbols_.end()) {
                for (const TypeSymbol& symbol : found->second) {
                  if (!can_see_from(unit, symbol.unit, symbol.visibility)) continue;
                  if (types_.is_interface(types_.unqualified(symbol.type))) {
                    iface = symbol.type;
                    break;
                  }
                }
              }
              if (types_.valid(iface) && types_.is_interface(types_.unqualified(iface))) {
                for (const ExtensionEvidence& evidence : extension_evidence_) {
                  if (!evidence.valid) continue;
                  if (evidence.unit != unit) continue;
                  if (types_.unqualified(evidence.interface_type) !=
                      types_.unqualified(iface)) {
                    continue;
                  }
                  if (rank(effective_visibility(evidence.visibility)) < 2) {
                    error(span, DiagId::SignatureVisibilityLeak,
                          "public declaration depends on non-public conformance evidence for '" +
                              type_name(iface) + "'");
                    return;
                  }
                }
              }
            }
            return;
          }
          check_constraint(constraint->lhs, visibility, span);
          check_constraint(constraint->rhs, visibility, span);
        };
    const auto check_constraints =
        [&](const std::vector<ast::ConstraintExpr*>& constraints,
            std::vector<InternedString> /*type_params*/, ast::Visibility decl_visibility,
            Span span) {
          for (const ast::ConstraintExpr* constraint : constraints) {
            check_constraint(constraint, decl_visibility, span);
          }
        };
    const auto check_outer_constraints =
        [&](const std::vector<std::pair<InternedString, ast::ConstraintExpr*>>& constraints,
            ast::Visibility decl_visibility, Span span) {
          for (const auto& entry : constraints) {
            check_constraint(entry.second, decl_visibility, span);
          }
        };
    for (const ast::FuncDecl* function : program.functions) {
      if (effective_visibility(function->visibility) == ast::Visibility::Private) continue;
      check_leak(function->return_type, function->visibility, function->span);
      for (const ast::Param& param : function->params) {
        check_leak(param.type, function->visibility, param.span);
      }
      check_constraints(function->type_constraints, function->type_params,
                        function->visibility, function->span);
    }
    for (const ast::StructDecl* declaration : program.structs) {
      if (effective_visibility(declaration->visibility) == ast::Visibility::Private) continue;
      for (const ast::FieldDecl& field : declaration->fields) {
        if (!field.is_private) {
          check_leak(field.type, declaration->visibility, field.span);
        }
      }
      check_constraints(declaration->type_constraints, declaration->type_params,
                        declaration->visibility, declaration->span);
      for (const ast::FuncDecl* method : declaration->methods) {
        if (method->is_private ||
            effective_visibility(method->visibility) == ast::Visibility::Private) {
          continue;
        }
        check_leak(method->return_type, declaration->visibility, method->span);
        for (const ast::Param& param : method->params) {
          check_leak(param.type, declaration->visibility, param.span);
        }
        check_constraints(method->type_constraints, method->type_params,
                          declaration->visibility, method->span);
        check_outer_constraints(method->outer_constraints, declaration->visibility,
                                method->span);
      }
    }
    for (const ast::UnionDecl* declaration : program.unions) {
      if (effective_visibility(declaration->visibility) == ast::Visibility::Private) continue;
      check_constraints(declaration->type_constraints, declaration->type_params,
                        declaration->visibility, declaration->span);
    }
    for (const ast::VariantDecl* declaration : program.variants) {
      if (effective_visibility(declaration->visibility) == ast::Visibility::Private) continue;
      check_constraints(declaration->type_constraints, declaration->type_params,
                        declaration->visibility, declaration->span);
    }
    for (const ast::InterfaceDecl* declaration : program.interfaces) {
      if (effective_visibility(declaration->visibility) == ast::Visibility::Private) continue;
      check_constraints(declaration->type_constraints, declaration->type_params,
                        declaration->visibility, declaration->span);
      for (const ast::InterfaceMethodDecl& method : declaration->methods) {
        check_leak(method.return_type, declaration->visibility, method.span);
        for (const ast::Param& param : method.params) {
          check_leak(param.type, declaration->visibility, param.span);
        }
        check_constraints(method.type_constraints, method.type_params,
                          declaration->visibility, method.span);
        check_outer_constraints(method.outer_constraints, declaration->visibility,
                                method.span);
      }
    }
    for (const ast::TypeAliasDecl* declaration : program.type_aliases) {
      check_leak(declaration->target, declaration->visibility, declaration->span);
      check_constraints(declaration->type_constraints, declaration->type_params,
                        declaration->visibility, declaration->span);
    }
    for (const ast::ExternVarDecl* declaration : program.extern_vars) {
      check_leak(declaration->type, declaration->visibility, declaration->span);
    }
    for (const ast::ExportVarDecl* declaration : program.export_vars) {
      check_leak(declaration->type, declaration->visibility, declaration->span);
    }
    for (const ast::GlobalVarDecl* declaration : program.global_vars) {
      check_leak(declaration->type, declaration->visibility, declaration->span);
    }
    for (const ast::GlobalConstDecl* declaration : program.global_consts) {
      check_leak(declaration->type, declaration->visibility, declaration->span);
    }
  }
}

void HirBuilder::check_public_evidence_visibility() {
  for (std::uint32_t unit = 0; unit < programs_.size(); ++unit) {
    const ast::Program& program = *programs_[unit];
    std::function<void(const ast::ConstraintExpr*, ast::Visibility, Span)> check =
        [&](const ast::ConstraintExpr* constraint, ast::Visibility visibility, Span span) {
          if (constraint == nullptr) return;
          if (constraint->kind != ast::ConstraintExpr::Kind::Atom) {
            check(constraint->lhs, visibility, span);
            check(constraint->rhs, visibility, span);
            return;
          }
          if (effective_visibility(visibility) != ast::Visibility::Public ||
              constraint->atom == nullptr ||
              constraint->atom->kind != ast::NodeKind::NamedType) {
            return;
          }
          const std::string_view constraint_name =
              interner_.view(static_cast<const ast::NamedType&>(*constraint->atom).name);
          TypeId iface = types_.error_type();
          if (const auto found =
                  type_symbols_.find(interner_.intern(constraint_name));
              found != type_symbols_.end()) {
            for (const TypeSymbol& symbol : found->second) {
              if (!can_see_from(unit, symbol.unit, symbol.visibility)) continue;
              if (types_.is_interface(types_.unqualified(symbol.type))) {
                iface = symbol.type;
                break;
              }
            }
          }
          if (!types_.valid(iface) || !types_.is_interface(types_.unqualified(iface))) {
            return;
          }
          for (const ExtensionEvidence& evidence : extension_evidence_) {
            if (!evidence.valid || evidence.unit != unit) continue;
            if (types_.unqualified(evidence.interface_type) !=
                types_.unqualified(iface)) {
              continue;
            }
            if (effective_visibility(evidence.visibility) != ast::Visibility::Public) {
              error(span, DiagId::SignatureVisibilityLeak,
                    "public declaration depends on non-public conformance evidence for '" +
                        type_name(iface) + "'");
              return;
            }
          }
        };
    const auto check_list =
        [&](const std::vector<ast::ConstraintExpr*>& constraints,
            ast::Visibility visibility, Span span) {
          for (const ast::ConstraintExpr* constraint : constraints) {
            check(constraint, visibility, span);
          }
        };
    const auto check_outer =
        [&](const std::vector<std::pair<InternedString, ast::ConstraintExpr*>>& constraints,
            ast::Visibility visibility, Span span) {
          for (const auto& entry : constraints) check(entry.second, visibility, span);
        };
    for (const ast::FuncDecl* function : program.functions) {
      check_list(function->type_constraints, function->visibility, function->span);
    }
    for (const ast::StructDecl* declaration : program.structs) {
      check_list(declaration->type_constraints, declaration->visibility,
                 declaration->span);
      for (const ast::FuncDecl* method : declaration->methods) {
        check_list(method->type_constraints, declaration->visibility, method->span);
        check_outer(method->outer_constraints, declaration->visibility, method->span);
      }
    }
    for (const ast::UnionDecl* declaration : program.unions) {
      check_list(declaration->type_constraints, declaration->visibility,
                 declaration->span);
    }
    for (const ast::VariantDecl* declaration : program.variants) {
      check_list(declaration->type_constraints, declaration->visibility,
                 declaration->span);
    }
    for (const ast::InterfaceDecl* declaration : program.interfaces) {
      check_list(declaration->type_constraints, declaration->visibility,
                 declaration->span);
      for (const ast::InterfaceMethodDecl& method : declaration->methods) {
        check_list(method.type_constraints, declaration->visibility, method.span);
        check_outer(method.outer_constraints, declaration->visibility, method.span);
      }
    }
    for (const ast::TypeAliasDecl* declaration : program.type_aliases) {
      check_list(declaration->type_constraints, declaration->visibility,
                 declaration->span);
    }
  }
}

std::string HirBuilder::type_key(std::uint32_t unit, std::string_view name,
                                 ast::Visibility /*visibility*/) const {
  // Type identity is per declaring unit: public same-name types in different units are
  // distinct types (unqualified lookup prefers the current unit, otherwise it is ambiguous).
  return "$u" + std::to_string(unit) + "$" + std::string(name);
}

void HirBuilder::set_comptime_environment(const TargetInfo& target, const BuildConfig& build,
                                          const std::map<std::string, std::string>& defines) {
  comptime_target_ = &target;
  comptime_build_ = &build;
  comptime_defines_ = &defines;
  debug_assertions_ = build.debug_assertions;
}

bool HirBuilder::reserve_generic_instantiation(Span span) {
  if (generic_instantiation_count_ >= kMaxGenericInstantiations) {
    if (!generic_limit_reported_) {
      error(span, DiagId::LimitExceeded,
            "generic instantiation limit exceeded (" +
                std::to_string(kMaxGenericInstantiations) + " instances)");
      generic_limit_reported_ = true;
    }
    return false;
  }
  ++generic_instantiation_count_;
  return true;
}
}  // namespace muc
