// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      built-in identifier shadow checks across declaration headers
// not:       local variable shadowing (checked while lowering bodies)
// pass:      pre-declaration → hir
// concept:   reserved identifiers

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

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

}  // namespace muc
