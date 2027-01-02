// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      global variables/constants and default-argument tables
// not:       comptime manifest evaluation
// pass:      sema → hir
// concept:   globals and default arguments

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

void HirBuilder::declare_global_vars() {
  for (std::size_t unit_index = 0; unit_index < programs_.size(); ++unit_index) {
    current_unit_ = static_cast<std::uint32_t>(unit_index);
    for (const ast::GlobalVarDecl* declaration : programs_[unit_index]->global_vars) {
      if (declaration->type == nullptr) continue;
      const TypeId type = lower_type(*declaration->type);
      if (types_.is_error(type)) continue;
      if (!declaration->is_unsafe) {
        error(declaration->span, DiagId::UnsafeUnitVarMissing,
              "unit-level variables must be declared unsafe");
        continue;
      }
      const ast::Visibility visibility = effective_visibility(declaration->visibility);
      if (declaration->init != nullptr) {
        // A compile-time constant initializer becomes static storage (no runtime init).
        // Only scalar/static-array types have a static data representation: null and empty
        // array literals are static-data expressions but must fall through to the
        // runtime-initialized unit object path for pointers, class handles and dynamic
        // arrays (otherwise the variable is registered nowhere and later lookups fail).
        const TypeId base = types_.unqualified(type);
        const bool static_data_type =
            types_.is_integer(base) || types_.is_float(base) || types_.is_bool(base) ||
            types_.is_enum(base) || types_.kind(base) == TypeKind::Array;
        if (static_data_type && is_static_data_expr(*declaration->init)) {
          auto bytes = eval_static_data(*declaration->init, type);
          if (!bytes.has_value()) continue;
          (void)register_static_unit_data(declaration->name, type, /*is_const=*/false,
                                          std::move(*bytes), declaration->span, visibility);
          continue;
        }
        // `unsafe T x = expr;` is a runtime-initialized unit object of any type (S15.7.R02.2).
        if (types_.is_void(type)) {
          error(declaration->span, DiagId::SemaTypeMismatch,
                "a unit variable cannot have type 'void'");
          continue;
        }
        (void)register_runtime_unit_object(declaration->name, type, /*is_const=*/false,
                                           declaration->declaration_order, declaration->init,
                                           declaration->span, visibility);
        continue;
      }
      std::unordered_set<std::uint32_t> seen;
      if (!type_is_pod(type, seen)) {
        error(declaration->span, DiagId::UnsafeUnitVarType,
              "a bare unsafe unit variable must have a POD type; add an explicit initializer");
        continue;
      }
      bool duplicate = false;
      if (const auto found = extern_vars_.find(declaration->name);
          found != extern_vars_.end()) {
        for (const ExternVarSymbol& symbol : found->second) {
          if (symbol.unit == current_unit_) duplicate = true;
        }
      }
      if (!duplicate) {
        if (const auto found = manifest_symbols_.find(declaration->name);
            found != manifest_symbols_.end()) {
          for (const ManifestSymbol& symbol : found->second) {
            if (symbol.unit == current_unit_) duplicate = true;
          }
        }
      }
      if (duplicate) {
        error(declaration->span, DiagId::SemaDuplicateName,
              "duplicate global variable '" +
                  std::string(interner_.view(declaration->name)) + "'");
        continue;
      }
      const InternedString linker_name = unit_global_symbol(
          current_unit_, declaration->name);
      extern_vars_[declaration->name].push_back(
          {type, current_unit_, visibility, linker_name, /*is_runtime_object=*/false,
           /*is_const_object=*/false});
      hir::DefinedGlobal global;
      global.name = linker_name;
      global.type = type;
      unit_.defined_globals.push_back(global);
    }
  }
}

bool HirBuilder::register_static_unit_data(InternedString name, TypeId type, bool is_const,
                                           std::vector<std::uint8_t> bytes, Span span,
                                           ast::Visibility visibility) {
  bool duplicate = false;
  if (const auto found = extern_vars_.find(name); found != extern_vars_.end()) {
    for (const ExternVarSymbol& symbol : found->second) {
      if (symbol.unit == current_unit_) duplicate = true;
    }
  }
  if (!duplicate) {
    if (const auto found = manifest_symbols_.find(name); found != manifest_symbols_.end()) {
      for (const ManifestSymbol& symbol : found->second) {
        if (symbol.unit == current_unit_) duplicate = true;
      }
    }
  }
  if (duplicate) {
    error(span, DiagId::SemaDuplicateName,
          "duplicate unit-level constant or variable '" +
              std::string(interner_.view(name)) + "'");
    return false;
  }
  const InternedString symbol = unit_global_symbol(current_unit_, name);
  extern_vars_[name].push_back({type, current_unit_, effective_visibility(visibility), symbol,
                                /*is_runtime_object=*/true, /*is_const_object=*/is_const});
  hir::DefinedGlobal global;
  global.name = symbol;
  global.type = type;
  global.initializer.kind = hir::GlobalInitializer::Kind::Bytes;
  global.initializer.bytes = std::move(bytes);
  global.is_const = is_const;
  unit_.defined_globals.push_back(std::move(global));
  return true;
}

void HirBuilder::predeclare_manifest_consts() {
  const auto simple_scalar_name = [](std::string_view name) {
    return name == "bool" || name == "int" || name == "uint" || name == "long" ||
           name == "ulong" || name == "short" || name == "ushort" || name == "byte" ||
           name == "char" || name == "isize" || name == "usize" || name == "float" ||
           name == "double";
  };
  const std::function<bool(const ast::Expr&)> simple_initializer =
      [&](const ast::Expr& expr) -> bool {
    switch (expr.kind) {
      case ast::NodeKind::IntLiteral:
      case ast::NodeKind::FloatLiteral:
      case ast::NodeKind::BoolLiteral:
      case ast::NodeKind::CharLiteral:
      case ast::NodeKind::Identifier: return true;
      case ast::NodeKind::Paren:
        return simple_initializer(*static_cast<const ast::ParenExpr&>(expr).inner);
      case ast::NodeKind::Unary:
        return simple_initializer(*static_cast<const ast::UnaryExpr&>(expr).operand);
      case ast::NodeKind::Binary: {
        const auto& binary = static_cast<const ast::BinaryExpr&>(expr);
        return simple_initializer(*binary.lhs) && simple_initializer(*binary.rhs);
      }
      default: return false;
    }
  };
  for (std::size_t unit_index = 0; unit_index < programs_.size(); ++unit_index) {
    current_unit_ = static_cast<std::uint32_t>(unit_index);
    for (const ast::GlobalConstDecl* declaration : programs_[unit_index]->global_consts) {
      if (declaration->type == nullptr || declaration->init == nullptr) continue;
      if (declaration->type->kind != ast::NodeKind::NamedType) continue;
      const auto& named = static_cast<const ast::NamedType&>(*declaration->type);
      if (named.is_const || named.is_weak) continue;
      if (!simple_scalar_name(interner_.view(named.name))) continue;
      if (!simple_initializer(*declaration->init)) continue;
      const TypeId type = lower_type(*declaration->type);
      if (types_.is_error(type)) continue;
      const bool integer = types_.is_integer(type);
      const bool floating = types_.is_float(type);
      const bool boolean = types_.is_bool(type);
      if (!integer && !floating && !boolean) continue;
      // Predeclaration is a probe for forward references; diagnostics are emitted once in
      // declare_global_consts when the final value is validated.
      manifest_error_reported_ = true;
      auto value = eval_manifest(*declaration->init);
      manifest_error_reported_ = false;
      if (!value.has_value()) continue;
      if (boolean) {
        if (value->kind != ManifestConstant::Kind::Bool) continue;
      } else if (floating) {
        if (value->kind == ManifestConstant::Kind::Bool ||
            value->kind == ManifestConstant::Kind::String ||
            value->kind == ManifestConstant::Kind::Function ||
            value->kind == ManifestConstant::Kind::Null) {
          continue;
        }
        if (value->kind == ManifestConstant::Kind::Integer) {
          value->floating = static_cast<double>(value->integer);
          value->kind = ManifestConstant::Kind::Float;
        }
      } else {
        if (value->kind != ManifestConstant::Kind::Integer) continue;
        const std::uint64_t bits = types_.info(type).bits;
        const bool signed_integer = types_.is_signed_integer(type);
        bool fits = true;
        if (bits < 64) {
          if (signed_integer) {
            const std::int64_t min = -(std::int64_t{1} << (bits - 1));
            const std::int64_t max = (std::int64_t{1} << (bits - 1)) - 1;
            fits = value->integer >= min && value->integer <= max;
          } else {
            fits = value->integer >= 0 &&
                   static_cast<std::uint64_t>(value->integer) <
                       (std::uint64_t{1} << bits);
          }
        }
        if (!fits) continue;
      }
      auto& symbols = manifest_symbols_[declaration->name];
      bool duplicate = false;
      for (const ManifestSymbol& symbol : symbols) {
        if (symbol.unit == current_unit_) duplicate = true;
      }
      if (duplicate) continue;
      value->type = type;
      symbols.push_back({*value, current_unit_,
                         effective_visibility(declaration->visibility)});
      predeclared_consts_.insert(declaration);
    }
  }
}

void HirBuilder::declare_global_consts() {
  for (std::size_t unit_index = 0; unit_index < programs_.size(); ++unit_index) {
    current_unit_ = static_cast<std::uint32_t>(unit_index);
    // Detect circular unit constants before evaluating in declaration order (A = B; B = A).
    std::unordered_map<InternedString, const ast::GlobalConstDecl*> by_name;
    for (const ast::GlobalConstDecl* declaration : programs_[unit_index]->global_consts) {
      if (declaration->init != nullptr) by_name.emplace(declaration->name, declaration);
    }
    std::unordered_map<std::uint32_t, int> color;
    std::vector<InternedString> stack;
    std::unordered_set<std::uint32_t> cyclic;
    std::function<void(const ast::Expr&, std::vector<InternedString>&)> collect_refs =
        [&](const ast::Expr& expr, std::vector<InternedString>& out) {
          switch (expr.kind) {
            case ast::NodeKind::Identifier: {
              const auto& identifier = static_cast<const ast::IdentifierExpr&>(expr);
              if (by_name.contains(identifier.name)) out.push_back(identifier.name);
              break;
            }
            case ast::NodeKind::Paren:
              collect_refs(*static_cast<const ast::ParenExpr&>(expr).inner, out);
              break;
            case ast::NodeKind::Unary:
              collect_refs(*static_cast<const ast::UnaryExpr&>(expr).operand, out);
              break;
            case ast::NodeKind::Binary: {
              const auto& binary = static_cast<const ast::BinaryExpr&>(expr);
              collect_refs(*binary.lhs, out);
              collect_refs(*binary.rhs, out);
              break;
            }
            case ast::NodeKind::Cast:
              collect_refs(*static_cast<const ast::CastExpr&>(expr).value, out);
              break;
            default: break;
          }
        };
    std::function<void(InternedString)> visit = [&](InternedString name) {
      int& state = color[name.value()];
      if (state == 1) {
        const auto found = std::find(stack.begin(), stack.end(), name);
        for (auto it = found; it != stack.end(); ++it) cyclic.insert(it->value());
        error(by_name.at(name)->span, DiagId::SemaNotConstant,
              "circular constant definition involving `" +
                  std::string(interner_.view(name)) + "`");
        return;
      }
      if (state == 2) return;
      state = 1;
      stack.push_back(name);
      std::vector<InternedString> refs;
      collect_refs(*by_name.at(name)->init, refs);
      for (InternedString reference : refs) visit(reference);
      stack.pop_back();
      state = 2;
    };
    for (const auto& entry : by_name) visit(entry.first);
    for (const ast::GlobalConstDecl* declaration : programs_[unit_index]->global_consts) {
      if (cyclic.contains(declaration->name.value())) continue;
      if (predeclared_consts_.contains(declaration)) continue;
      // Duplicate top-level names (manifest or runtime object) are unit-scoped.
      bool duplicate = false;
      if (const auto found = manifest_symbols_.find(declaration->name);
          found != manifest_symbols_.end()) {
        for (const ManifestSymbol& symbol : found->second) {
          if (symbol.unit == current_unit_) duplicate = true;
        }
      }
      if (!duplicate) {
        if (const auto found = extern_vars_.find(declaration->name);
            found != extern_vars_.end()) {
          for (const ExternVarSymbol& symbol : found->second) {
            if (symbol.unit == current_unit_) duplicate = true;
          }
        }
      }
      if (duplicate) {
        error(declaration->span, DiagId::SemaDuplicateName,
              "duplicate unit-level constant '" +
                  std::string(interner_.view(declaration->name)) + "'");
        continue;
      }
      TypeId type = types_.error_type();
      std::optional<ManifestConstant> auto_value;
      if (declaration->is_auto) {
        if (declaration->init == nullptr) continue;
        if (const auto data = infer_static_data(*declaration->init); data.has_value()) {
          (void)register_static_unit_data(declaration->name, data->type, /*is_const=*/true,
                                          data->bytes, declaration->span,
                                          declaration->visibility);
          continue;
        }
        manifest_error_reported_ = false;
        auto evaluated = eval_manifest(*declaration->init);
        if (!evaluated.has_value()) {
          if (!manifest_error_reported_) {
            error(declaration->init->span, DiagId::SemaNotConstant,
                  "a unit-level const with 'auto' requires a compile-time scalar or "
                  "static array initializer");
          }
          continue;
        }
        std::optional<TypeId> inferred;
        if (declaration->init->kind == ast::NodeKind::Identifier) {
          const auto& identifier = static_cast<const ast::IdentifierExpr&>(*declaration->init);
          if (const auto found = find_manifest(identifier.name, declaration->init->span, false);
              found.has_value() && types_.valid(found->type)) {
            inferred = found->type;
          }
        }
        if (!inferred.has_value()) inferred = infer_expr_type(*declaration->init);
        if (!inferred.has_value() || types_.is_error(*inferred) || types_.is_void(*inferred)) {
          switch (evaluated->kind) {
            case ManifestConstant::Kind::Bool: inferred = types_.bool_type(); break;
            case ManifestConstant::Kind::Float: inferred = types_.double_type(); break;
            case ManifestConstant::Kind::Integer:
              inferred = evaluated->integer >= std::numeric_limits<std::int32_t>::min() &&
                                 evaluated->integer <= std::numeric_limits<std::int32_t>::max()
                             ? types_.int_type()
                             : types_.long_type();
              break;
            default:
              error(declaration->init->span, DiagId::SemaUnsupported,
                    "cannot infer the type of this unit-level 'auto' constant");
              continue;
          }
        }
        type = *inferred;
        if (!types_.is_integer(type) && !types_.is_float(type) && !types_.is_bool(type)) {
          error(declaration->init->span, DiagId::SemaUnsupported,
                "a unit-level 'auto' constant must infer a scalar or static array type");
          continue;
        }
        auto_value = std::move(evaluated);
      } else {
        if (declaration->type == nullptr) continue;
        type = lower_type(*declaration->type);
        if (types_.is_error(type)) continue;
      }
      if (types_.kind(types_.unqualified(type)) == TypeKind::Array) {
        if (declaration->init == nullptr) continue;
        if (!is_static_data_expr(*declaration->init)) {
          // A non-constant array initializer remains a runtime-initialized unit object.
          (void)register_runtime_unit_object(declaration->name, type, /*is_const=*/true,
                                             declaration->declaration_order,
                                             declaration->init, declaration->span,
                                             declaration->visibility);
          continue;
        }
        auto bytes = eval_static_data(*declaration->init, type);
        if (!bytes.has_value()) continue;
        (void)register_static_unit_data(declaration->name, type, /*is_const=*/true,
                                        std::move(*bytes), declaration->span,
                                        declaration->visibility);
        continue;
      }
      const bool integer = types_.is_integer(type);
      const bool floating = types_.is_float(type);
      const bool boolean = types_.is_bool(type);
      if (!integer && !floating && !boolean) {
        // Complex unit const (pointer, function value, enum, aggregate, handle, array,
        // String, ...) is a runtime-initialized read-only unit object (S15.7.R01.1).
        if (declaration->init == nullptr) continue;
        if (types_.is_void(type)) {
          error(declaration->span, DiagId::SemaTypeMismatch,
                "a unit-level const cannot have type 'void'");
          continue;
        }
        (void)register_runtime_unit_object(declaration->name, type, /*is_const=*/true,
                                           declaration->declaration_order, declaration->init,
                                           declaration->span, declaration->visibility);
        continue;
      }
      if (declaration->init == nullptr) continue;
      manifest_error_reported_ = false;
      auto value = auto_value.has_value() ? auto_value : eval_manifest(*declaration->init);
      if (!value.has_value()) {
        if (!manifest_error_reported_) {
          error(declaration->init->span, DiagId::SemaNotConstant,
                "a unit-level const initializer must be a compile-time constant");
        }
        continue;
      }
      if (floating) {
        if (value->kind == ManifestConstant::Kind::Bool) {
          error(declaration->init->span, DiagId::SemaTypeMismatch,
                "cannot initialize a float constant from bool");
          continue;
        }
        if (value->kind == ManifestConstant::Kind::Integer) {
          value->floating = static_cast<double>(value->integer);
          value->kind = ManifestConstant::Kind::Float;
        }
      } else if (value->kind == ManifestConstant::Kind::Float) {
        error(declaration->init->span, DiagId::SemaTypeMismatch,
              "cannot initialize an integer constant from float");
        continue;
      } else if (boolean != (value->kind == ManifestConstant::Kind::Bool)) {
        error(declaration->init->span, DiagId::SemaTypeMismatch,
              "constant initializer type does not match its declared type");
        continue;
      } else if (value->kind != ManifestConstant::Kind::Integer &&
                 value->kind != ManifestConstant::Kind::Bool) {
        error(declaration->init->span, DiagId::SemaTypeMismatch,
              "constant initializer type does not match its declared type");
        continue;
      }
      if (integer && value->kind == ManifestConstant::Kind::Integer) {
        // S02.5.R07.5: the constant must fit its declared type.
        const std::uint64_t bits = types_.info(type).bits;
        const bool signed_integer = types_.is_signed_integer(type);
        bool fits = true;
        if (bits < 64) {
          if (signed_integer) {
            const std::int64_t min = -(std::int64_t{1} << (bits - 1));
            const std::int64_t max = (std::int64_t{1} << (bits - 1)) - 1;
            fits = value->integer >= min && value->integer <= max;
          } else {
            fits = value->integer >= 0 &&
                   static_cast<std::uint64_t>(value->integer) <
                       (std::uint64_t{1} << bits);
          }
        } else if (!signed_integer) {
          fits = true;
        }
        if (!fits) {
          error(declaration->init->span, DiagId::SemaNotConstant,
                "integer constant is out of range for its declared type");
          continue;
        }
      }
      value->type = type;
      manifest_symbols_[declaration->name].push_back(
          {*value, current_unit_, effective_visibility(declaration->visibility)});
    }
  }
}

bool HirBuilder::validate_default_arguments(
    const std::vector<ast::Param>& params, bool allowed, Span span,
    bool defer_const_expression) {
  bool ok = true;
  bool saw_default = false;
  const auto report_once = [&](Span at, DiagId id, std::string message) {
    const std::uint64_t key =
        (static_cast<std::uint64_t>(at.file.value()) << 32) | at.begin;
    if (!reported_default_argument_errors_.insert(key).second) return;
    error(at, id, std::move(message));
  };
  for (const ast::Param& param : params) {
    if (param.default_value == nullptr) {
      if (saw_default) {
        report_once(param.span, DiagId::DefaultParamNonTrailing,
                    "default arguments must be trailing parameters");
        ok = false;
      }
      continue;
    }
    saw_default = true;
    if (!allowed) {
      report_once(param.span, DiagId::DefaultParamContext,
                  "default arguments are not allowed here");
      ok = false;
    }
    if (param.mode != ast::ParamMode::Value && param.mode != ast::ParamMode::Const) {
      report_once(param.span, DiagId::DefaultParamKind,
                  "only by-value parameters may have default arguments");
      ok = false;
    }
    if (!defer_const_expression &&
        !eval_manifest(*param.default_value).has_value()) {
      report_once(param.default_value->span, DiagId::DefaultParamNonConst,
                  "a default argument must be a compile-time constant");
      ok = false;
    }
  }
  (void)span;
  return ok;
}

void HirBuilder::store_default_arguments(FuncId function,
                                         const std::vector<ast::Param>& params,
                                         std::size_t offset, bool prebuild) {
  std::vector<DefaultArgument> defaults(offset + params.size());
  bool any = false;
  for (std::size_t i = 0; i < params.size(); ++i) {
    DefaultArgument entry;
    entry.unit = current_unit_;
    entry.expr = params[i].default_value;
    if (prebuild && params[i].default_value != nullptr) {
      if (const auto constant = eval_manifest(*params[i].default_value);
          constant.has_value()) {
        ManifestConstant concrete = *constant;
        const hir::HirFunction& callee = unit_.function(function);
        TypeId param_type;
        if (offset + i < callee.params.size()) {
          param_type =
              types_.unqualified(callee.locals[callee.params[offset + i].value()].type);
        }
        if (!types_.valid(concrete.type)) concrete.type = param_type;
        // An unusable constant (e.g. `sizeof(T)` folded to isize for an int parameter)
        // falls back to the normal expression path, which reports the conversion error.
        const bool compatible =
            !types_.valid(param_type) ||
            types_.implicitly_convertible(concrete.type, param_type);
        if (types_.valid(concrete.type) && compatible) {
          entry.constant = concrete;
          entry.has_constant = true;
        } else if (types_.valid(concrete.type) && types_.valid(param_type)) {
          error(params[i].default_value->span, DiagId::SemaTypeMismatch,
                "cannot convert '" + std::string(types_.name(concrete.type)) +
                    "' to '" + std::string(types_.name(param_type)) + "'");
          entry.invalid = true;
        }
      }
    }
    defaults[offset + i] = std::move(entry);
    any = any || params[i].default_value != nullptr;
  }
  if (any) parameter_defaults_[function.value()] = std::move(defaults);
}

void HirBuilder::fill_default_arguments(FuncId function, std::vector<HirExprId>& args,
                                        Span span) {
  const hir::HirFunction& callee = unit_.function(function);
  const auto found = parameter_defaults_.find(function.value());
  if (args.size() >= callee.params.size()) return;
  const bool instance_method =
      !callee.params.empty() && callee.locals[callee.params[0].value()].name.valid() &&
      interner_.view(callee.locals[callee.params[0].value()].name) == "this";
  const std::size_t expected_args = callee.params.size() - (instance_method ? 1 : 0);
  const std::size_t got_args = args.size() - (instance_method ? 1 : 0);
  const std::string_view raw_callee_name = interner_.view(callee.name);
  std::string callee_display(raw_callee_name);
  if (const std::size_t ext = raw_callee_name.find(".__iface_ext_");
      ext != std::string_view::npos) {
    callee_display = std::string(raw_callee_name.substr(0, ext));
  }
  if (found == parameter_defaults_.end()) {
    error(span, DiagId::SemaArgumentCount,
          std::string(instance_method ? "method '" : "function '") + callee_display +
              "' expects " + std::to_string(expected_args) + " argument(s), got " +
              std::to_string(got_args));
    return;
  }
  const std::vector<DefaultArgument>& defaults = found->second;
  const std::uint32_t saved_unit = current_unit_;
  for (std::size_t i = args.size(); i < callee.params.size(); ++i) {
    if (i >= defaults.size() || defaults[i].expr == nullptr) {
      current_unit_ = saved_unit;
      error(span, DiagId::SemaArgumentCount,
            std::string(instance_method ? "method '" : "function '") + callee_display +
                "' is missing argument " + std::to_string(i + 1));
      return;
    }
    const hir::HirLocal& parameter = callee.locals[callee.params[i].value()];
    current_unit_ = defaults[i].unit;
    if (defaults[i].invalid) {
      current_unit_ = saved_unit;
      args.push_back(make_error(span));
      continue;
    }
    HirExprId value = defaults[i].has_constant
                          ? build_manifest_value(defaults[i].constant,
                                                defaults[i].expr->span)
                          : build_expr(*defaults[i].expr, parameter.type);
    current_unit_ = saved_unit;
    args.push_back(materialize_copy(value, span));
  }
}
}  // namespace muc
