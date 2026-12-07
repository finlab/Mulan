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

// Internal to this translation unit: builds the types declared before the directive and answers
// layout queries. It mirrors the declaration order rule of S18.5.R03: aggregates are
// pre-registered so pointer/weak fields may name a later type, but by-value fields require a
// complete type, and aliases/enums become visible only at their source position.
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
    // Generic templates are instantiated on demand. Only pure type-parameter templates with no
    // constraints or value parameters are layout-computable here (0.1 boundary).
    for (const ast::StructDecl* declaration : program.structs) {
      if (declaration->type_params.empty()) continue;
      if (std::any_of(declaration->type_constraints.begin(),
                      declaration->type_constraints.end(),
                      [](const ast::ConstraintExpr* constraint) { return constraint != nullptr; })) {
        continue;
      }
      if (std::any_of(declaration->value_params.begin(), declaration->value_params.end(),
                      [](bool value) { return value; })) {
        continue;
      }
      const std::string name(interner_.view(declaration->name));
      const auto inserted = generic_templates_.emplace(name, declaration);
      if (!inserted.second) inserted.first->second = nullptr;  // ambiguous template name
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
      base = instantiate(type.name, arguments);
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

 private:
  bool build_fields(const std::vector<ast::FieldDecl>& declarations,
                    std::vector<StructFieldSpec>& fields) {
    for (const ast::FieldDecl& field : declarations) {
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

  void complete_struct(const ast::StructDecl& declaration) {
    const std::string name(interner_.view(declaration.name));
    const auto found = named_.find(name);
    if (found == named_.end()) return;
    std::vector<StructFieldSpec> fields;
    if (!build_fields(declaration.fields, fields)) return;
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
    if (found == named_.end()) return;
    std::vector<StructFieldSpec> fields;
    if (!build_fields(declaration.fields, fields)) return;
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
        base = instantiate(interner_.view(generic.name), arguments);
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
    if (template_found == generic_templates_.end() || template_found->second == nullptr) {
      return std::nullopt;
    }
    const ast::StructDecl& declaration = *template_found->second;
    if (arguments.size() != declaration.type_params.size()) return std::nullopt;
    std::string key("$g$");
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
        types_.declare_aggregate_type(key, display, declaration.is_class);
    instances_.emplace(key, instance);
    const auto saved_bindings = bindings_;
    for (std::size_t i = 0; i < declaration.type_params.size(); ++i) {
      bindings_[std::string(interner_.view(declaration.type_params[i]))] = arguments[i];
    }
    std::optional<TypeId> result;
    std::vector<StructFieldSpec> fields;
    if (build_fields(declaration.fields, fields)) {
      if (declaration.is_class) {
        types_.complete_class(instance, fields);
      } else {
        types_.complete_struct(instance, fields, declaration.layout.packed,
                               declaration.layout.align, declaration.is_nocopy,
                               declaration.is_nomove);
      }
      if (types_.layout_valid(instance) && types_.has_layout(instance)) result = instance;
    }
    bindings_ = saved_bindings;
    --instance_depth_;
    return result;
  }

  StringInterner& interner_;
  TypeTable& types_;
  std::unordered_map<std::string, TypeId> named_;
  std::unordered_map<std::string, const ast::StructDecl*> generic_templates_;
  std::unordered_map<std::string, TypeId> instances_;
  std::unordered_map<std::string, TypeId> bindings_;
  std::size_t instance_depth_ = 0;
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

// Internal to this translation unit: one parsed prefix snapshot. LayoutProbe holds a reference to
// `types`, so the snapshot is heap-allocated once and never moved.
struct CachedPrefix {
  FileId file;
  std::size_t token_count = 0;
  std::vector<std::string> imported;
  DiagnosticSink quiet;
  ast::Program program;
  TypeTable types;
  std::unique_ptr<LayoutProbe> probe;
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
    const std::vector<std::string>& imported_types) {
  Impl& impl = *impl_;
  const bool hit = impl.cache != nullptr && impl.cache->file == prefix.file &&
                   impl.cache->token_count == prefix.tokens.size() &&
                   impl.cache->imported == imported_types;
  if (!hit) {
    // INVARIANT: the key is the exact prefix snapshot. A different end (earlier or later) or a
    // different import view rebuilds, so a cached later prefix can never answer an earlier
    // directive (S18.5.R03).
    auto cached = std::make_unique<CachedPrefix>(impl.target);
    cached->file = prefix.file;
    cached->token_count = prefix.tokens.size();
    cached->imported = imported_types;
    Parser parser(prefix, impl.sources, impl.interner, cached->quiet, impl.max_nesting,
                  imported_types);
    cached->program = parser.parse_program();
    cached->parse_ok = !cached->quiet.has_errors();
    if (cached->parse_ok) {
      cached->probe = std::make_unique<LayoutProbe>(impl.interner, cached->types);
      cached->probe->run(cached->program);
    }
    impl.cache = std::move(cached);
  }
  if (!impl.cache->parse_ok) return std::nullopt;
  return resolve_from_probe(*impl.cache->probe, impl.cache->types, type);
}

std::optional<DirectiveTypeLayout> resolve_directive_type(
    const DirectiveTypeRef& type, const TokenStream& prefix,
    const std::vector<std::string>& imported_types, const SourceManager& sources,
    StringInterner& interner, const TargetInfo& target, std::uint32_t max_nesting) {
  DirectiveLayoutResolver resolver(sources, interner, target, max_nesting);
  return resolver.resolve(type, prefix, imported_types);
}

}  // namespace muc