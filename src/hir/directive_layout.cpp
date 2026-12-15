// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      directive layout probe over the spliced prefix
// not:       see hir/directive_layout.hpp
// pass:      hir helper for the load layer's directive callback
// concept:   directive type layout

#include "hir/directive_layout.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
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

// Internal to this translation unit: layout of a type exported by another unit.
struct ImportedTypeLayout {
  std::string qualified_name;
  std::uint64_t bits = 0;
  std::uint32_t align = 1;
  bool is_class = false;
};

// A generic template whose layout is computable from type arguments alone.
struct GenericTemplateRef {
  const ast::StructDecl* struct_decl = nullptr;
  const ast::UnionDecl* union_decl = nullptr;
  bool ambiguous = false;

  [[nodiscard]] const std::vector<InternedString>& type_params() const {
    return struct_decl != nullptr ? struct_decl->type_params : union_decl->type_params;
  }
};

// A generic argument reduced to the facts that affect layout.
struct ImportedTypeArg {
  std::uint64_t bits = 0;
  std::uint32_t align = 1;
  bool is_class = false;
};

// Internal to this translation unit: builds the types declared before the directive and answers
// layout queries. It mirrors the declaration order rule of S18.5.R03: aggregates are
// pre-registered so pointer/weak fields may name a later type, but by-value fields require a
// complete type, and aliases/enums become visible only at their source position.
class LayoutProbe {
 public:
  using ImportResolver =
      std::function<std::optional<ImportedTypeLayout>(std::string_view name)>;
  using ImportGenericResolver = std::function<std::optional<ImportedTypeLayout>(
      std::string_view name, const std::vector<ImportedTypeArg>& arguments)>;

  LayoutProbe(StringInterner& interner, TypeTable& types, std::string key_prefix = {},
              ImportResolver import_resolver = {},
              ImportGenericResolver import_generic_resolver = {})
      : interner_(interner),
        types_(types),
        key_prefix_(std::move(key_prefix)),
        import_resolver_(std::move(import_resolver)),
        import_generic_resolver_(std::move(import_generic_resolver)) {}

  void run(const ast::Program& program) {
    unit_public_ = program.unit_visibility == ast::Visibility::Public;
    for (const ast::StructDecl* declaration : program.structs) {
      if (!declaration->type_params.empty()) continue;
      const std::string name(interner_.view(declaration->name));
      const TypeId id =
          types_.declare_aggregate_type(key_prefix_ + name, name, declaration->is_class);
      named_.emplace(name, id);
      if (exports(declaration->visibility)) exported_.emplace(name, id);
    }
    for (const ast::UnionDecl* declaration : program.unions) {
      if (!declaration->type_params.empty()) continue;
      const std::string name(interner_.view(declaration->name));
      const TypeId id = types_.declare_union(key_prefix_ + name, name);
      named_.emplace(name, id);
      if (exports(declaration->visibility)) exported_.emplace(name, id);
    }
    // Generic templates are instantiated on demand. Only pure type-parameter templates with no
    // constraints or value parameters are layout-computable here (0.1 boundary).
    const auto add_template = [&](const std::string& name, GenericTemplateRef reference,
                                  ast::Visibility visibility) {
      const auto inserted = generic_templates_.emplace(name, reference);
      if (!inserted.second) {
        inserted.first->second.ambiguous = true;
        exported_templates_.erase(name);
      } else if (exports(visibility)) {
        exported_templates_.emplace(name, reference);
      }
    };
    const auto layout_template_eligible = [](const std::vector<ast::ConstraintExpr*>& constraints,
                                             const std::vector<bool>& value_params) {
      return std::none_of(constraints.begin(), constraints.end(),
                          [](const ast::ConstraintExpr* constraint) {
                            return constraint != nullptr;
                          }) &&
             std::none_of(value_params.begin(), value_params.end(),
                          [](bool value) { return value; });
    };
    for (const ast::StructDecl* declaration : program.structs) {
      if (declaration->type_params.empty()) continue;
      if (!layout_template_eligible(declaration->type_constraints,
                                    declaration->value_params)) {
        continue;
      }
      const std::string name(interner_.view(declaration->name));
      add_template(name, GenericTemplateRef{declaration, nullptr, false},
                   declaration->visibility);
    }
    for (const ast::UnionDecl* declaration : program.unions) {
      if (declaration->type_params.empty()) continue;
      if (!layout_template_eligible(declaration->type_constraints,
                                    declaration->value_params)) {
        continue;
      }
      const std::string name(interner_.view(declaration->name));
      add_template(name, GenericTemplateRef{nullptr, declaration, false},
                   declaration->visibility);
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
      if (!declaration->type_params.empty()) continue;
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

  [[nodiscard]] std::optional<TypeId> find(std::string_view name) {
    if (const auto builtin = types_.builtin_from(name)) return builtin;
    const auto found = named_.find(std::string(name));
    if (found != named_.end()) return found->second;
    if (!import_resolver_) return std::nullopt;
    const auto imported = import_resolver_(name);
    if (!imported.has_value()) return std::nullopt;
    if (const auto cached = imported_ids_.find(imported->qualified_name);
        cached != imported_ids_.end()) {
      return cached->second;
    }
    const TypeId id = types_.opaque_type(key_prefix_ + "$imp$" + imported->qualified_name,
                                         imported->qualified_name, imported->bits,
                                         imported->align, imported->is_class);
    imported_ids_.emplace(imported->qualified_name, id);
    return id;
  }

  // Layout of a public type declared by this unit, for another unit's import resolver.
  [[nodiscard]] std::optional<ImportedTypeLayout> exported_layout(
      std::string_view name) const {
    const auto found = exported_.find(std::string(name));
    if (found == exported_.end()) return std::nullopt;
    const TypeInfo& info = types_.info(found->second);
    return ImportedTypeLayout{std::string(name), info.bits, info.align,
                              types_.kind(found->second) == TypeKind::Class};
  }

  // Layout of a public generic instance, with arguments reduced to layout facts. The template
  // is instantiated in this unit's own table with opaque argument stand-ins.
  [[nodiscard]] std::optional<ImportedTypeLayout> exported_generic_layout(
      std::string_view name, const std::vector<ImportedTypeArg>& arguments) {
    if (exported_templates_.find(std::string(name)) == exported_templates_.end()) {
      return std::nullopt;
    }
    std::vector<TypeId> ids;
    ids.reserve(arguments.size());
    for (const ImportedTypeArg& argument : arguments) {
      std::string key = key_prefix_ + "$arg$" + std::to_string(argument.bits) + ":" +
                        std::to_string(argument.align) + (argument.is_class ? ":c" : ":s");
      ids.push_back(types_.opaque_type(key, "<argument>", argument.bits, argument.align,
                                       argument.is_class));
    }
    const auto instance = instantiate(name, ids);
    if (!instance.has_value()) return std::nullopt;
    const TypeInfo& info = types_.info(*instance);
    return ImportedTypeLayout{std::string(name), info.bits, info.align,
                              types_.kind(*instance) == TypeKind::Class};
  }

  // Resolves a directive type reference: named or generic base, qualifiers, and declarators.
  [[nodiscard]] std::optional<TypeId> resolve_ref(const DirectiveTypeRef& type) {
    std::optional<TypeId> base;
    if (type.type_args.empty()) {
      base = find(type.name);
    } else {
      std::vector<TypeId> arguments;
      arguments.reserve(type.type_args.size());
      for (const DirectiveTypeRef& argument : type.type_args) {
        const auto id = resolve_ref(argument);
        if (!id.has_value()) return std::nullopt;
        arguments.push_back(*id);
      }
      base = resolve_generic(type.name, arguments);
    }
    if (!base.has_value()) return std::nullopt;
    if (type.is_dynamic) return std::nullopt;
    TypeId id = *base;
    if (type.is_const) id = types_.const_type(id);
    if (type.is_weak) {
      // A weak reference is only meaningful for a class handle.
      if (types_.kind(id) != TypeKind::Class) return std::nullopt;
      id = types_.weak_to(id);
    }
    for (const DirectiveTypeOp& op : type.ops) {
      switch (op.kind) {
        case DirectiveTypeOpKind::Pointer: id = types_.pointer_to(id); break;
        case DirectiveTypeOpKind::FixedArray:
          if (op.length == 0 || op.length > std::numeric_limits<std::uint32_t>::max()) {
            return std::nullopt;
          }
          id = types_.array_of(id, op.length);
          break;
        case DirectiveTypeOpKind::DynamicArray: id = types_.dynamic_array_of(id); break;
      }
    }
    return id;
  }

  // Instantiates a local template, or asks the import resolver for an imported template's
  // layout and represents the instance as an opaque type in this table.
  [[nodiscard]] std::optional<TypeId> resolve_generic(
      std::string_view name, const std::vector<TypeId>& arguments) {
    if (generic_templates_.find(std::string(name)) != generic_templates_.end()) {
      return instantiate(name, arguments);
    }
    if (!import_generic_resolver_) return std::nullopt;
    std::vector<ImportedTypeArg> layouts;
    layouts.reserve(arguments.size());
    for (const TypeId argument : arguments) {
      const TypeInfo& info = types_.info(argument);
      layouts.push_back({info.bits, info.align, types_.kind(argument) == TypeKind::Class});
    }
    const auto imported = import_generic_resolver_(name, layouts);
    if (!imported.has_value()) return std::nullopt;
    if (const auto cached = imported_ids_.find(imported->qualified_name);
        cached != imported_ids_.end()) {
      return cached->second;
    }
    const TypeId id = types_.opaque_type(key_prefix_ + "$imp$" + imported->qualified_name,
                                         imported->qualified_name, imported->bits,
                                         imported->align, imported->is_class);
    imported_ids_.emplace(imported->qualified_name, id);
    return id;
  }

 private:
  // A declaration is imported when it is explicitly public, or when the unit header is public
  // and the declaration has no narrower visibility.
  [[nodiscard]] bool exports(ast::Visibility visibility) const {
    if (visibility == ast::Visibility::Public) return true;
    return visibility == ast::Visibility::None && unit_public_;
  }

  [[nodiscard]] std::optional<TypeId> build_anonymous_union(
      const ast::FieldDecl& declaration) {
    const TypeId type = types_.declare_union(
        key_prefix_ + "$anon$" + std::to_string(anonymous_counter_++), "$anon");
    std::vector<StructFieldSpec> fields;
    for (const ast::FieldDecl& member : declaration.anonymous_members) {
      if (member.is_anonymous_union) {
        const auto nested = build_anonymous_union(member);
        if (!nested.has_value()) return std::nullopt;
        fields.push_back({"$anon$" + std::to_string(fields.size()), *nested, false, false,
                          false});
        continue;
      }
      if (!member.name.valid() || member.type == nullptr) continue;
      const auto member_type = lower(*member.type);
      if (!member_type.has_value() || types_.is_void(*member_type) ||
          !types_.has_layout(*member_type)) {
        return std::nullopt;
      }
      fields.push_back({std::string(interner_.view(member.name)), *member_type,
                        member.is_private, false, member.is_const});
    }
    types_.complete_union(type, fields, /*packed=*/false, /*explicit_align=*/0);
    if (!types_.layout_valid(type) || !types_.has_layout(type)) return std::nullopt;
    return type;
  }

  bool build_fields(const std::vector<ast::FieldDecl>& declarations,
                    std::vector<StructFieldSpec>& fields) {
    for (const ast::FieldDecl& field : declarations) {
      if (field.is_anonymous_union) {
        const auto anon = build_anonymous_union(field);
        if (!anon.has_value()) return false;
        fields.push_back(
            {"$anon$" + std::to_string(fields.size()), *anon, false, false, false});
        continue;
      }
      if (!field.name.valid() || field.type == nullptr) continue;
      const auto type = lower(*field.type);
      if (!type.has_value() || types_.is_void(*type) || !types_.has_layout(*type)) {
        return false;
      }
      fields.push_back({std::string(interner_.view(field.name)), *type, field.is_private, false,
                        field.is_const});
    }
    return true;
  }

  // A deferred `align(N)` (value parameter, `sizeof`, ...) only reaches this pass when the
  // parser could not fold it; without HIR constant evaluation the layout is unknown, so the
  // type stays incomplete instead of silently using the natural alignment.
  [[nodiscard]] static bool layout_resolved(const ast::LayoutSpec& layout) {
    return layout.align_expr == nullptr || layout.align != 0;
  }

  void complete_struct(const ast::StructDecl& declaration) {
    const std::string name(interner_.view(declaration.name));
    const auto found = named_.find(name);
    if (found == named_.end()) return;
    std::vector<StructFieldSpec> fields;
    if (!build_fields(declaration.fields, fields)) return;
    if (!layout_resolved(declaration.layout)) return;
    if (declaration.is_class) {
      types_.complete_class(found->second, fields, declaration.is_shared);
    } else {
      types_.complete_struct(found->second, fields, declaration.layout.packed,
                             declaration.layout.align, declaration.is_nocopy,
                             declaration.is_nomove);
    }
  }

  void complete_union(const ast::UnionDecl& declaration) {
    const std::string name(interner_.view(declaration.name));
    const auto found = named_.find(name);
    if (found == named_.end()) return;
    std::vector<StructFieldSpec> fields;
    if (!build_fields(declaration.fields, fields)) return;
    if (!layout_resolved(declaration.layout)) return;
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
    TypeId underlying = types_.int_type();
    if (declaration.underlying != nullptr && !declaration.underlying->is_const) {
      if (const auto resolved = lower(*declaration.underlying); resolved.has_value()) {
        switch (types_.kind(*resolved)) {
          case TypeKind::Byte:
          case TypeKind::Char:
          case TypeKind::Short:
          case TypeKind::UShort:
          case TypeKind::Int:
          case TypeKind::UInt:
          case TypeKind::Long: underlying = *resolved; break;
          default: break;
        }
      }
    }
    named_.emplace(name, types_.enum_type(key_prefix_ + name, name, variants, underlying));
    if (exports(declaration.visibility)) exported_.emplace(name, named_.at(name));
  }

  void declare_alias(const ast::TypeAliasDecl& declaration) {
    if (declaration.target == nullptr) return;
    const auto target = lower(*declaration.target);
    if (!target.has_value()) return;
    const std::string name(interner_.view(declaration.name));
    named_[name] = *target;
    if (exports(declaration.visibility)) exported_[name] = *target;
  }

  [[nodiscard]] std::optional<TypeId> lower(const ast::TypeExpr& expr) {
    std::optional<TypeId> base;
    switch (expr.kind) {
      case ast::NodeKind::NamedType: {
        const auto& named = static_cast<const ast::NamedType&>(expr);
        const std::string name(interner_.view(named.name));
        if (const auto bound = bindings_.find(name); bound != bindings_.end()) {
          base = bound->second;
        } else {
          base = find(name);
        }
        break;
      }
      case ast::NodeKind::GenericType: {
        const auto& generic = static_cast<const ast::GenericType&>(expr);
        if (std::any_of(generic.value_args.begin(), generic.value_args.end(),
                        [](const ast::Expr* value) { return value != nullptr; })) {
          return std::nullopt;
        }
        std::vector<TypeId> arguments;
        arguments.reserve(generic.args.size());
        for (const ast::TypeExpr* argument : generic.args) {
          const auto id = argument != nullptr ? lower(*argument) : std::nullopt;
          if (!id.has_value()) return std::nullopt;
          arguments.push_back(*id);
        }
        base = resolve_generic(interner_.view(generic.name), arguments);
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

  // Instantiates a pure type-parameter template. The placeholder is registered before the
  // fields so pointer/weak self-references resolve; a recursive by-value use leaves it
  // incomplete and the caller's has_layout check rejects it.
  [[nodiscard]] std::optional<TypeId> instantiate(std::string_view name,
                                                  const std::vector<TypeId>& arguments) {
    const auto template_found = generic_templates_.find(std::string(name));
    if (template_found == generic_templates_.end() || template_found->second.ambiguous ||
        (template_found->second.struct_decl == nullptr &&
         template_found->second.union_decl == nullptr)) {
      return std::nullopt;
    }
    const GenericTemplateRef& reference = template_found->second;
    const std::vector<InternedString>& type_params = reference.type_params();
    if (arguments.size() != type_params.size()) return std::nullopt;
    std::string key = key_prefix_ + "$g$";
    key += name;
    for (const TypeId argument : arguments) {
      key += ':';
      key += std::to_string(argument.value());
    }
    if (const auto cached = instances_.find(key); cached != instances_.end()) {
      return cached->second;
    }
    if (instance_depth_ >= 256) return std::nullopt;
    ++instance_depth_;
    std::string display(name);
    display += '<';
    for (std::size_t i = 0; i < arguments.size(); ++i) {
      if (i > 0) display += ", ";
      display += types_.name(arguments[i]);
    }
    display += '>';
    const TypeId instance =
        reference.struct_decl != nullptr
            ? types_.declare_aggregate_type(key, display, reference.struct_decl->is_class)
            : types_.declare_union(key, display);
    instances_.emplace(key, instance);
    const auto saved_bindings = bindings_;
    for (std::size_t i = 0; i < type_params.size(); ++i) {
      bindings_[std::string(interner_.view(type_params[i]))] = arguments[i];
    }
    std::optional<TypeId> result;
    std::vector<StructFieldSpec> fields;
    if (reference.struct_decl != nullptr) {
      if (build_fields(reference.struct_decl->fields, fields) &&
          layout_resolved(reference.struct_decl->layout)) {
        const ast::StructDecl& declaration = *reference.struct_decl;
        if (declaration.is_class) {
          types_.complete_class(instance, fields, declaration.is_shared);
        } else {
          types_.complete_struct(instance, fields, declaration.layout.packed,
                                 declaration.layout.align, declaration.is_nocopy,
                                 declaration.is_nomove);
        }
        if (types_.layout_valid(instance) && types_.has_layout(instance)) result = instance;
      }
    } else {
      if (build_fields(reference.union_decl->fields, fields) &&
          layout_resolved(reference.union_decl->layout)) {
        const ast::UnionDecl& declaration = *reference.union_decl;
        types_.complete_union(instance, fields, declaration.layout.packed,
                              declaration.layout.align);
        if (types_.layout_valid(instance) && types_.has_layout(instance)) result = instance;
      }
    }
    bindings_ = saved_bindings;
    --instance_depth_;
    return result;
  }

  StringInterner& interner_;
  TypeTable& types_;
  std::string key_prefix_;
  ImportResolver import_resolver_;
  ImportGenericResolver import_generic_resolver_;
  std::unordered_map<std::string, TypeId> named_;
  std::unordered_map<std::string, TypeId> exported_;
  std::unordered_map<std::string, TypeId> imported_ids_;
  std::unordered_map<std::string, GenericTemplateRef> generic_templates_;
  std::unordered_map<std::string, GenericTemplateRef> exported_templates_;
  std::unordered_map<std::string, TypeId> instances_;
  std::unordered_map<std::string, TypeId> bindings_;
  std::size_t instance_depth_ = 0;
  std::size_t anonymous_counter_ = 0;
  bool unit_public_ = false;
};

// Internal to this translation unit.
std::optional<DirectiveTypeLayout> resolve_from_probe(LayoutProbe& probe, TypeTable& types,
                                                      const DirectiveTypeRef& type) {
  const auto current = probe.resolve_ref(type);
  if (!current.has_value() || !types.valid(*current) || !types.layout_valid(*current) ||
      !types.has_layout(*current)) {
    return std::nullopt;
  }
  const TypeInfo& info = types.info(*current);
  return DirectiveTypeLayout{info.bits, info.align};
}

// Internal to this translation unit: the units a name may resolve through, given the current
// unit's direct imports. A dotted name selects one direct import; an unqualified name considers
// every direct import (the caller rejects ambiguity).
struct ImportCandidate {
  LayoutProbe* probe = nullptr;
  std::string unit_name;
};
struct ImportCandidates {
  std::string type_name;
  std::vector<ImportCandidate> probes;
};

ImportCandidates import_candidates(
    const std::unordered_map<std::string, std::unique_ptr<LayoutProbe>>& units,
    const std::vector<std::string>& uses, std::string_view name) {
  ImportCandidates result;
  result.type_name = std::string(name);
  if (const std::size_t dot = result.type_name.rfind('.'); dot != std::string::npos) {
    const std::string unit_name = result.type_name.substr(0, dot);
    result.type_name = result.type_name.substr(dot + 1);
    if (std::find(uses.begin(), uses.end(), unit_name) == uses.end()) return result;
    const auto found = units.find(unit_name);
    if (found != units.end()) result.probes.push_back({found->second.get(), unit_name});
    return result;
  }
  for (const std::string& use : uses) {
    const auto found = units.find(use);
    if (found != units.end()) result.probes.push_back({found->second.get(), use});
  }
  return result;
}

// Internal to this translation unit: resolves a non-generic name against a unit's direct
// imports. An unqualified name must be exported by exactly one direct import.
std::optional<ImportedTypeLayout> resolve_imported_layout(
    const std::unordered_map<std::string, std::unique_ptr<LayoutProbe>>& units,
    const std::vector<std::string>& uses, std::string_view name) {
  const ImportCandidates candidates = import_candidates(units, uses, name);
  std::optional<ImportedTypeLayout> result;
  for (const ImportCandidate& candidate : candidates.probes) {
    const auto layout = candidate.probe->exported_layout(candidates.type_name);
    if (!layout.has_value()) continue;
    if (result.has_value()) return std::nullopt;  // ambiguous unqualified name
    result = ImportedTypeLayout{candidate.unit_name + "." + candidates.type_name,
                                layout->bits, layout->align, layout->is_class};
  }
  return result;
}

// Internal to this translation unit: resolves a generic instance against a unit's direct
// imports, instantiating in the exporting unit with layout-only argument stand-ins.
std::optional<ImportedTypeLayout> resolve_imported_generic(
    const std::unordered_map<std::string, std::unique_ptr<LayoutProbe>>& units,
    const std::vector<std::string>& uses, std::string_view name,
    const std::vector<ImportedTypeArg>& arguments) {
  const ImportCandidates candidates = import_candidates(units, uses, name);
  std::optional<ImportedTypeLayout> result;
  for (const ImportCandidate& candidate : candidates.probes) {
    const auto layout =
        candidate.probe->exported_generic_layout(candidates.type_name, arguments);
    if (!layout.has_value()) continue;
    if (result.has_value()) return std::nullopt;  // ambiguous unqualified name
    std::string qualified =
        candidate.unit_name + "." + candidates.type_name + "<";
    for (std::size_t i = 0; i < arguments.size(); ++i) {
      if (i > 0) qualified += ",";
      qualified += std::to_string(arguments[i].bits) + "/" +
                   std::to_string(arguments[i].align) + (arguments[i].is_class ? "c" : "s");
    }
    qualified += ">";
    result = ImportedTypeLayout{std::move(qualified), layout->bits, layout->align,
                                layout->is_class};
  }
  return result;
}

// Internal to this translation unit: one parsed prefix snapshot. LayoutProbe holds a reference to
// `types`, so the snapshot is heap-allocated once and never moved.
struct CachedPrefix {
  FileId file;
  std::size_t token_count = 0;
  std::vector<std::string> imported;
  std::vector<std::string> unit_names;
  DiagnosticSink quiet;
  ast::Program program;
  TypeTable types;
  std::unordered_map<std::string, std::unique_ptr<LayoutProbe>> units;
  std::unique_ptr<LayoutProbe> current;
  bool parse_ok = false;

  explicit CachedPrefix(const TargetInfo& target) : types(target) {}
};

struct DirectiveLayoutResolver::Impl {
  const SourceManager& sources;
  StringInterner& interner;
  const TargetInfo& target;
  std::uint32_t max_nesting = 256;
  std::unique_ptr<CachedPrefix> cache;
};

DirectiveLayoutResolver::DirectiveLayoutResolver(const SourceManager& sources,
                                                 StringInterner& interner,
                                                 const TargetInfo& target,
                                                 std::uint32_t max_nesting)
    : impl_(std::make_unique<Impl>(Impl{sources, interner, target, max_nesting, nullptr})) {}

DirectiveLayoutResolver::~DirectiveLayoutResolver() = default;

std::optional<DirectiveTypeLayout> DirectiveLayoutResolver::resolve(
    const DirectiveTypeRef& type, const TokenStream& prefix,
    const std::vector<std::string>& imported_types,
    const DirectiveImportedUnits& units) {
  Impl& impl = *impl_;
  std::vector<std::string> unit_names;
  unit_names.reserve(units.size());
  for (const DirectiveImportedUnit& unit : units) unit_names.push_back(unit.name);
  const bool hit = impl.cache != nullptr && impl.cache->file == prefix.file &&
                   impl.cache->token_count == prefix.tokens.size() &&
                   impl.cache->imported == imported_types &&
                   impl.cache->unit_names == unit_names;
  if (!hit) {
    // INVARIANT: the key is the exact prefix snapshot. A different end (earlier or later) or a
    // different import view rebuilds, so a cached later prefix can never answer an earlier
    // directive (S18.5.R03).
    auto cached = std::make_unique<CachedPrefix>(impl.target);
    cached->file = prefix.file;
    cached->token_count = prefix.tokens.size();
    cached->imported = imported_types;
    cached->unit_names = unit_names;
    Parser parser(prefix, impl.sources, impl.interner, cached->quiet, impl.max_nesting,
                  imported_types);
    cached->program = parser.parse_program();
    cached->parse_ok = !cached->quiet.has_errors();
    if (cached->parse_ok) {
      const std::string prelude = "std.string";
      // The loader's view is in dependency order: each unit's probes already exist when its
      // dependents are built.
      for (const DirectiveImportedUnit& unit : units) {
        const auto* program = static_cast<const ast::Program*>(unit.program);
        if (program == nullptr) continue;
        std::vector<std::string> uses = program->uses;
        if (unit.name != prelude) uses.push_back(prelude);
        auto* units_map = &cached->units;
        auto import_resolver = [units_map, uses](std::string_view name) {
          return resolve_imported_layout(*units_map, uses, name);
        };
        auto import_generic = [units_map, uses](
                                  std::string_view name,
                                  const std::vector<ImportedTypeArg>& arguments) {
          return resolve_imported_generic(*units_map, uses, name, arguments);
        };
        auto probe = std::make_unique<LayoutProbe>(
            impl.interner, cached->types, "$u$" + unit.name + ".",
            std::move(import_resolver), std::move(import_generic));
        probe->run(*program);
        cached->units.emplace(unit.name, std::move(probe));
      }
      std::vector<std::string> current_uses = cached->program.uses;
      if (cached->program.unit_name != prelude) current_uses.push_back(prelude);
      auto* units_map = &cached->units;
      auto import_resolver = [units_map, current_uses](std::string_view name) {
        return resolve_imported_layout(*units_map, current_uses, name);
      };
      auto import_generic = [units_map, current_uses](
                                std::string_view name,
                                const std::vector<ImportedTypeArg>& arguments) {
        return resolve_imported_generic(*units_map, current_uses, name, arguments);
      };
      cached->current = std::make_unique<LayoutProbe>(
          impl.interner, cached->types, "", std::move(import_resolver),
          std::move(import_generic));
      cached->current->run(cached->program);
    }
    impl.cache = std::move(cached);
  }
  if (!impl.cache->parse_ok || impl.cache->current == nullptr) return std::nullopt;
  return resolve_from_probe(*impl.cache->current, impl.cache->types, type);
}

std::optional<DirectiveTypeLayout> resolve_directive_type(
    const DirectiveTypeRef& type, const TokenStream& prefix,
    const std::vector<std::string>& imported_types, const SourceManager& sources,
    StringInterner& interner, const TargetInfo& target, std::uint32_t max_nesting) {
  DirectiveLayoutResolver resolver(sources, interner, target, max_nesting);
  return resolver.resolve(type, prefix, imported_types, {});
}

}  // namespace muc