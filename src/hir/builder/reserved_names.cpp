// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      built-in identifier shadow checks across declaration headers
// not:       local variable shadowing (checked while lowering bodies)
// pass:      pre-declaration → hir
// concept:   reserved identifiers

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <algorithm>
#include <functional>
#include <string>
#include <string_view>

namespace muc {

using namespace hir_detail;

void HirBuilder::check_reserved_declarations() {
  std::function<void(const ast::FieldDecl&)> check_field;
  check_field = [&](const ast::FieldDecl& field) {
    if (field.name.valid()) {
      check_shadowing_identifier(field.name, field.span, "a field");
    }
    for (const ast::FieldDecl& nested : field.anonymous_members) {
      check_field(nested);
    }
  };
  const auto check_function = [&](const ast::FuncDecl* function, const char* kind) {
    if (function == nullptr) return;
    if (!function->is_operator && function->name.valid()) {
      check_shadowing_identifier(function->name, function->span, kind);
    }
    for (InternedString param : function->type_params) {
      check_shadowing_identifier(param, function->span, "a type parameter");
    }
    for (const ast::Param& param : function->params) {
      if (param.name.valid()) {
        check_shadowing_identifier(param.name, param.span, "a parameter");
      }
    }
  };
  const auto check_type_params = [&](const std::vector<InternedString>& params,
                                     Span span) {
    for (InternedString param : params) {
      check_shadowing_identifier(param, span, "a type parameter");
    }
  };

  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    const ast::Program* program = programs_[unit];
    for (const ast::EnumDecl* declaration : program->enums) {
      check_shadowing_identifier(declaration->name, declaration->span, "an enum");
      for (const ast::EnumVariantDecl& variant : declaration->variants) {
        check_shadowing_identifier(variant.name, variant.span, "an enum variant");
      }
    }
    for (const ast::StructDecl* declaration : program->structs) {
      check_shadowing_identifier(declaration->name, declaration->span,
                                 declaration->is_class ? "a class" : "a struct");
      check_type_params(declaration->type_params, declaration->span);
      for (const ast::FieldDecl& field : declaration->fields) check_field(field);
      for (const ast::FuncDecl* method : declaration->methods) {
        check_function(method, "a method");
      }
    }
    for (const ast::UnionDecl* declaration : program->unions) {
      check_shadowing_identifier(declaration->name, declaration->span, "a union");
      check_type_params(declaration->type_params, declaration->span);
      for (const ast::FieldDecl& field : declaration->fields) check_field(field);
    }
    for (const ast::VariantDecl* declaration : program->variants) {
      check_shadowing_identifier(declaration->name, declaration->span, "a variant");
      check_type_params(declaration->type_params, declaration->span);
      for (const ast::VariantAltDecl& alt : declaration->alternatives) {
        check_shadowing_identifier(alt.name, alt.span, "a variant alternative");
      }
    }
    for (const ast::InterfaceDecl* declaration : program->interfaces) {
      check_shadowing_identifier(declaration->name, declaration->span, "an interface");
      check_type_params(declaration->type_params, declaration->span);
      for (const ast::InterfaceMethodDecl& method : declaration->methods) {
        if (!method.is_operator && method.name.valid()) {
          check_shadowing_identifier(method.name, method.span, "a method");
        }
        check_type_params(method.type_params, method.span);
        for (const ast::Param& param : method.params) {
          if (param.name.valid()) {
            check_shadowing_identifier(param.name, param.span, "a parameter");
          }
        }
      }
    }
    for (const ast::TypeAliasDecl* declaration : program->type_aliases) {
      check_type_params(declaration->type_params, declaration->span);
    }
    for (const ast::ExtendDecl* declaration : program->extends) {
      for (const ast::FuncDecl* method : declaration->methods) {
        check_function(method, "a method");
      }
    }
    for (const ast::FuncDecl* function : program->functions) {
      check_function(function, "a function");
    }
    for (const ast::GlobalVarDecl* declaration : program->global_vars) {
      if (declaration->name.valid()) {
        check_shadowing_identifier(declaration->name, declaration->span,
                                   "a global variable");
      }
    }
    for (const ast::GlobalConstDecl* declaration : program->global_consts) {
      if (declaration->name.valid()) {
        check_shadowing_identifier(declaration->name, declaration->span,
                                   "a global constant");
      }
    }
    for (const ast::ExternVarDecl* declaration : program->extern_vars) {
      if (declaration->name.valid()) {
        check_shadowing_identifier(declaration->name, declaration->span,
                                   "an extern variable");
      }
    }
    for (const ast::ExportVarDecl* declaration : program->export_vars) {
      if (declaration->name.valid()) {
        check_shadowing_identifier(declaration->name, declaration->span,
                                   "an export variable");
      }
    }
  }
}

void HirBuilder::check_type_parameter_shadowing() {
  const auto check_list = [&](const std::vector<InternedString>& params,
                              const std::vector<bool>& value_params, Span span,
                              const std::vector<InternedString>& outer,
                              std::string_view owner_kind, std::string_view owner_name) {
    std::vector<InternedString> seen;
    for (std::size_t i = 0; i < params.size(); ++i) {
      const InternedString param = params[i];
      if (!param.valid()) continue;
      const std::string name(interner_.view(param));
      if (std::find(seen.begin(), seen.end(), param) != seen.end()) {
        error(span, DiagId::SemaDuplicateName,
              "duplicate generic parameter '" + name + "' in " +
                  std::string(owner_kind) + " '" + std::string(owner_name) + "'");
        continue;
      }
      seen.push_back(param);
      if (i < value_params.size() && value_params[i]) continue;
      if (std::find(outer.begin(), outer.end(), param) != outer.end()) {
        error(span, DiagId::SemaDuplicateName,
              "type parameter '" + name + "' shadows an enclosing type parameter of " +
                  std::string(owner_kind) + " '" + std::string(owner_name) + "'");
        continue;
      }
      if (peek_type(name).has_value()) {
        error(span, DiagId::SemaDuplicateName,
              "type parameter '" + name + "' shadows the visible type '" + name + "'");
      }
    }
  };
  const auto outer_names = [&](const std::vector<InternedString>& params,
                               const std::vector<bool>& value_params) {
    std::vector<InternedString> names;
    for (std::size_t i = 0; i < params.size(); ++i) {
      if (i < value_params.size() && value_params[i]) continue;
      names.push_back(params[i]);
    }
    return names;
  };
  for (std::size_t unit = 0; unit < programs_.size(); ++unit) {
    current_unit_ = static_cast<std::uint32_t>(unit);
    const ast::Program* program = programs_[unit];
    for (const ast::StructDecl* declaration : program->structs) {
      const std::vector<InternedString> outer =
          outer_names(declaration->type_params, declaration->value_params);
      const std::string_view owner = declaration->is_class ? "class" : "struct";
      check_list(declaration->type_params, declaration->value_params, declaration->span, {},
                 owner, interner_.view(declaration->name));
      for (const ast::FuncDecl* method : declaration->methods) {
        check_list(method->type_params, method->value_params, method->span, outer, owner,
                   interner_.view(declaration->name));
      }
    }
    for (const ast::UnionDecl* declaration : program->unions) {
      check_list(declaration->type_params, declaration->value_params, declaration->span, {},
                 "union", interner_.view(declaration->name));
    }
    for (const ast::VariantDecl* declaration : program->variants) {
      check_list(declaration->type_params, {}, declaration->span, {}, "variant",
                 interner_.view(declaration->name));
    }
    for (const ast::InterfaceDecl* declaration : program->interfaces) {
      const std::vector<InternedString> outer =
          outer_names(declaration->type_params, declaration->value_params);
      check_list(declaration->type_params, declaration->value_params, declaration->span, {},
                 "interface", interner_.view(declaration->name));
      for (const ast::InterfaceMethodDecl& method : declaration->methods) {
        check_list(method.type_params, method.value_params, method.span, outer,
                   "interface", interner_.view(declaration->name));
      }
    }
    for (const ast::TypeAliasDecl* declaration : program->type_aliases) {
      check_list(declaration->type_params, declaration->value_params, declaration->span, {},
                 "type alias", interner_.view(declaration->name));
    }
    for (const ast::ExtendDecl* declaration : program->extends) {
      if (declaration->target == nullptr ||
          declaration->target->kind != ast::NodeKind::GenericType) {
        continue;
      }
      const auto& generic = static_cast<const ast::GenericType&>(*declaration->target);
      std::vector<InternedString> outer;
      for (std::size_t i = 0; i < generic.args.size(); ++i) {
        if (i < generic.value_param_flags.size() && generic.value_param_flags[i]) continue;
        const ast::TypeExpr* argument = generic.args[i];
        if (argument == nullptr || argument->kind != ast::NodeKind::NamedType) continue;
        outer.push_back(static_cast<const ast::NamedType&>(*argument).name);
      }
      const std::string_view extension_name = interner_.view(generic.name);
      check_list(outer, {}, declaration->target->span, {}, "extension", extension_name);
      for (const ast::FuncDecl* method : declaration->methods) {
        check_list(method->type_params, method->value_params, method->span, outer,
                   "extension", extension_name);
      }
    }
    for (const ast::FuncDecl* function : program->functions) {
      check_list(function->type_params, function->value_params, function->span, {},
                 "function", interner_.view(function->name));
    }
  }
}

}  // namespace muc
