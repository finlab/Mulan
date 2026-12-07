// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      directive layout probe over the spliced prefix
// not:       see hir/directive_layout.hpp
// pass:      hir helper for the load layer's directive callback
// concept:   directive type layout

#include "hir/directive_layout.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/string_interner.hpp"
#include "diag/diagnostic_sink.hpp"
#include "syntax/ast/ast.hpp"
#include "syntax/parse/parser.hpp"
#include "types/type_table.hpp"

namespace muc {
namespace {

// Builds the types declared before the directive and answers layout queries. It mirrors the
// declaration order rule of S18.5.R03: aggregates are pre-registered so pointer/weak fields may
// name a later type, but by-value fields require a complete type, and aliases/enums become
// visible only at their source position.
class LayoutProbe {
 public:
  LayoutProbe(StringInterner& interner, TypeTable& types) : interner_(interner), types_(types) {}

  void run(const ast::Program& program) {
    for (const ast::StructDecl* declaration : program.structs) {
      if (!declaration->type_params.empty()) continue;
      const std::string name(interner_.view(declaration->name));
      named_.emplace(name, types_.declare_aggregate_type(name, name, declaration->is_class));
    }
    for (const ast::UnionDecl* declaration : program.unions) {
      const std::string name(interner_.view(declaration->name));
      named_.emplace(name, types_.declare_union(name, name));
    }

    struct Work {
      std::uint32_t begin = 0;
      enum class Kind { Struct, Union, Enum, Alias } kind = Kind::Struct;
      const void* node = nullptr;
    };
    std::vector<Work> work;
    for (const ast::StructDecl* declaration : program.structs) {
      if (!declaration->type_params.empty()) continue;
      work.push_back({declaration->span.begin, Work::Kind::Struct, declaration});
    }
    for (const ast::UnionDecl* declaration : program.unions) {
      work.push_back({declaration->span.begin, Work::Kind::Union, declaration});
    }
    for (const ast::EnumDecl* declaration : program.enums) {
      work.push_back({declaration->span.begin, Work::Kind::Enum, declaration});
    }
    for (const ast::TypeAliasDecl* declaration : program.type_aliases) {
      if (!declaration->type_params.empty()) continue;
      work.push_back({declaration->span.begin, Work::Kind::Alias, declaration});
    }
    std::sort(work.begin(), work.end(),
              [](const Work& lhs, const Work& rhs) { return lhs.begin < rhs.begin; });
    for (const Work& item : work) {
      switch (item.kind) {
        case Work::Kind::Struct:
          complete_struct(*static_cast<const ast::StructDecl*>(item.node));
          break;
        case Work::Kind::Union:
          complete_union(*static_cast<const ast::UnionDecl*>(item.node));
          break;
        case Work::Kind::Enum: declare_enum(*static_cast<const ast::EnumDecl*>(item.node)); break;
        case Work::Kind::Alias:
          declare_alias(*static_cast<const ast::TypeAliasDecl*>(item.node));
          break;
      }
    }
  }

  [[nodiscard]] std::optional<TypeId> find(std::string_view name) const {
    if (const auto builtin = types_.builtin_from(name)) return builtin;
    const auto found = named_.find(std::string(name));
    if (found == named_.end()) return std::nullopt;
    return found->second;
  }

 private:
  void complete_struct(const ast::StructDecl& declaration) {
    const std::string name(interner_.view(declaration.name));
    const auto found = named_.find(name);
    if (found == named_.end()) {
      return;
    }
    std::vector<StructFieldSpec> fields;
    for (const ast::FieldDecl& field : declaration.fields) {
      if (!field.name.valid() || field.type == nullptr) continue;
      const auto type = lower(*field.type);
      if (!type.has_value() || types_.is_void(*type) || !types_.has_layout(*type)) {
        return;
      }
      fields.push_back({std::string(interner_.view(field.name)), *type, field.is_private, false,
                        field.is_const});
    }
    if (declaration.is_class) {
      types_.complete_class(found->second, fields);
    } else {
      types_.complete_struct(found->second, fields, declaration.layout.packed,
                             declaration.layout.align, declaration.is_nocopy,
                             declaration.is_nomove);
    }
      }

  void complete_union(const ast::UnionDecl& declaration) {
    const std::string name(interner_.view(declaration.name));
    const auto found = named_.find(name);
    if (found == named_.end()) {
      return;
    }
    std::vector<StructFieldSpec> fields;
    for (const ast::FieldDecl& field : declaration.fields) {
      if (!field.name.valid() || field.type == nullptr) continue;
      const auto type = lower(*field.type);
      if (!type.has_value() || types_.is_void(*type) || !types_.has_layout(*type)) {
        return;
      }
      fields.push_back({std::string(interner_.view(field.name)), *type, field.is_private, false,
                        field.is_const});
    }
    types_.complete_union(found->second, fields, declaration.layout.packed,
                          declaration.layout.align);
      }

  void declare_enum(const ast::EnumDecl& declaration) {
    const std::string name(interner_.view(declaration.name));
    std::vector<std::pair<std::string, std::int64_t>> variants;
    std::int64_t next = 0;
    for (const ast::EnumVariantDecl& variant : declaration.variants) {
      const std::string variant_name(interner_.view(variant.name));
      const std::int64_t value = variant.has_value ? variant.value : next;
      variants.emplace_back(variant_name, value);
      next = value == std::numeric_limits<std::int64_t>::max() ? value : value + 1;
    }
    named_.emplace(name, types_.enum_type(name, variants));
  }

  void declare_alias(const ast::TypeAliasDecl& declaration) {
    if (declaration.target == nullptr) return;
    const auto target = lower(*declaration.target);
    if (!target.has_value()) return;
    named_.emplace(std::string(interner_.view(declaration.name)), *target);
  }

  [[nodiscard]] std::optional<TypeId> lower(const ast::TypeExpr& expr) {
    std::optional<TypeId> base;
    switch (expr.kind) {
      case ast::NodeKind::NamedType: {
        const auto& named = static_cast<const ast::NamedType&>(expr);
        base = find(interner_.view(named.name));
        break;
      }
      case ast::NodeKind::PointerType: {
        const auto& pointer = static_cast<const ast::PointerType&>(expr);
        const auto element =
            pointer.element != nullptr ? lower(*pointer.element) : std::nullopt;
        if (element.has_value()) base = types_.pointer_to(*element);
        break;
      }
      case ast::NodeKind::ArrayType: {
        const auto& array = static_cast<const ast::ArrayType&>(expr);
        const auto element = array.element != nullptr ? lower(*array.element) : std::nullopt;
        if (!element.has_value()) break;
        if (array.length == nullptr) {
          if (array.rank == 1) base = types_.dynamic_array_of(*element);
        } else if (array.rank == 1 && array.length->kind == ast::NodeKind::IntLiteral) {
          const auto& literal = static_cast<const ast::IntLiteral&>(*array.length);
          if (literal.value <= std::numeric_limits<std::uint32_t>::max()) {
            base = types_.array_of(*element, literal.value);
          }
        }
        break;
      }
      case ast::NodeKind::FunctionType: {
        const auto& function = static_cast<const ast::FunctionType&>(expr);
        std::vector<TypeId> params;
        for (const ast::TypeExpr* param : function.params) {
          const auto type = param != nullptr ? lower(*param) : std::nullopt;
          if (!type.has_value()) return std::nullopt;
          params.push_back(*type);
        }
        const auto result =
            function.return_type != nullptr ? lower(*function.return_type) : std::nullopt;
        if (!result.has_value()) return std::nullopt;
        base = function.is_delegate
                   ? types_.delegate_type(params, *result, function.is_unsafe,
                                          function.is_noexcept)
                   : types_.function_pointer_type(params, *result, function.is_unsafe,
                                                  function.is_noexcept);
        break;
      }
      default: return std::nullopt;
    }
    if (!base.has_value()) return std::nullopt;
    if (expr.is_dynamic) return std::nullopt;
    TypeId id = *base;
    if (expr.is_const) id = types_.const_type(id);
    if (expr.is_weak) id = types_.weak_to(id);
    return id;
  }

  StringInterner& interner_;
  TypeTable& types_;
  std::unordered_map<std::string, TypeId> named_;
};

}  // namespace

std::optional<DirectiveTypeLayout> resolve_directive_type(
    const DirectiveTypeRef& type, const TokenStream& prefix,
    const std::vector<std::string>& imported_types, const SourceManager& sources,
    StringInterner& interner, const TargetInfo& target, std::uint32_t max_nesting) {
  DiagnosticSink quiet;
  Parser parser(prefix, sources, interner, quiet, max_nesting, imported_types);
  ast::Program program = parser.parse_program();
  if (quiet.has_errors()) return std::nullopt;

  TypeTable types(target);
  LayoutProbe probe(interner, types);
  probe.run(program);

  const auto found = probe.find(type.name);
  if (!found.has_value()) return std::nullopt;
  TypeId current = *found;
  if (type.is_dynamic) return std::nullopt;
  if (type.is_const) current = types.const_type(current);
  if (type.is_weak) current = types.weak_to(current);
  for (std::uint32_t depth = 0; depth < type.pointer_depth; ++depth) {
    current = types.pointer_to(current);
  }
  if (!types.valid(current) || !types.has_layout(current)) return std::nullopt;
  const TypeInfo& info = types.info(current);
  return DirectiveTypeLayout{info.bits, info.align};
}

}  // namespace muc