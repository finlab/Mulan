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
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/string_interner.hpp"
#include "diag/diagnostic_sink.hpp"
#include "load/unit_loader.hpp"
#include "source/unit_name.hpp"
#include "syntax/ast/ast.hpp"
#include "syntax/parse/parser.hpp"
#include "types/type_table.hpp"

namespace muc {

namespace {
enum TraitBit : std::uint32_t {
  kTraitIsValue = 1u << 0,
  kTraitIsReference = 1u << 1,
  kTraitIsClass = 1u << 2,
  kTraitIsConst = 1u << 3,
  kTraitIsPod = 1u << 4,
  kTraitCopyable = 1u << 5,
  kTraitMovable = 1u << 6,
  kTraitHasDefault = 1u << 7,
  kTraitNothrowMoveable = 1u << 8,
  kTraitNothrowDefault = 1u << 9,
  kTraitNothrowAssignable = 1u << 10,
  kTraitPackedSafe = 1u << 11,
  kTraitUnionMemberSafe = 1u << 12,
  kTraitSendable = 1u << 13,
  kTraitShareable = 1u << 14,
  kTraitConstShareable = 1u << 15,
};

struct HookFacts {
  bool has_dtor = false;
  bool has_copy_ctor = false;
  bool has_move_ctor = false;
  bool has_copy_assign = false;
  bool has_move_assign = false;
  bool copy_ctor_noexcept = true;
  bool move_ctor_noexcept = true;
  bool copy_assign_noexcept = true;
  bool move_assign_noexcept = true;
  bool has_user_ctor = false;
  bool zero_arg_ctor = false;
  bool zero_arg_ctor_noexcept = true;

  [[nodiscard]] bool manual() const {
    return has_dtor || has_copy_ctor || has_move_ctor || has_copy_assign ||
           has_move_assign;
  }
};

HookFacts collect_hooks(const ast::StructDecl& declaration) {
  HookFacts facts;
  for (const ast::FuncDecl* method : declaration.methods) {
    if (method == nullptr) continue;
    if (method->is_destructor) facts.has_dtor = true;
    if (method->is_copy_constructor) {
      facts.has_copy_ctor = true;
      facts.copy_ctor_noexcept = method->is_noexcept;
    }
    if (method->is_move_constructor) {
      facts.has_move_ctor = true;
      facts.move_ctor_noexcept = method->is_noexcept;
    }
    if (method->is_copy_assignment) {
      facts.has_copy_assign = true;
      facts.copy_assign_noexcept = method->is_noexcept;
    }
    if (method->is_move_assignment) {
      facts.has_move_assign = true;
      facts.move_assign_noexcept = method->is_noexcept;
    }
    if (method->is_constructor && !method->is_copy_constructor &&
        !method->is_move_constructor) {
      facts.has_user_ctor = true;
      const bool zero = std::all_of(
          method->params.begin(), method->params.end(),
          [](const ast::Param& param) { return param.default_value != nullptr; });
      if (zero) {
        facts.zero_arg_ctor = true;
        facts.zero_arg_ctor_noexcept = method->is_noexcept;
      }
    }
  }
  return facts;
}
}  // namespace

// Internal to this translation unit: layout of a type exported by another unit.
struct ImportedTypeLayout {
  std::string qualified_name;
  std::uint64_t bits = 0;
  std::uint32_t align = 1;
  bool is_class = false;
  std::uint32_t traits = 0;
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
  std::uint32_t traits = 0;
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
    for (const ast::InterfaceDecl* declaration : program.interfaces) {
      if (declaration == nullptr || !declaration->name.valid()) continue;
      const std::string name(interner_.view(declaration->name));
      if (declaration->type_params.empty()) {
        const TypeId id = types_.interface_type(key_prefix_ + name, name);
        named_.emplace(name, id);
        if (exports(declaration->visibility)) exported_.emplace(name, id);
      } else {
        generic_interfaces_.insert(name);
        if (exports(declaration->visibility)) exported_generic_interfaces_.insert(name);
      }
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
    // Constraints gate instantiation in the real pipeline, not the layout: a constrained
    // template (for example std.vector's `Vector<T> where T: movable(T)`) still has a
    // layout computable from its fields. Value parameters are bound to the concrete integer
    // argument given at the directive type operand.
    for (const ast::StructDecl* declaration : program.structs) {
      if (declaration->type_params.empty()) continue;
      const std::string name(interner_.view(declaration->name));
      add_template(name, GenericTemplateRef{declaration, nullptr, false},
                   declaration->visibility);
    }
    for (const ast::UnionDecl* declaration : program.unions) {
      if (declaration->type_params.empty()) continue;
      const std::string name(interner_.view(declaration->name));
      add_template(name, GenericTemplateRef{nullptr, declaration, false},
                   declaration->visibility);
    }

    struct Work {
      std::uint32_t begin = 0;
      enum class Kind { Struct, Union, Enum, Alias, Variant } kind = Kind::Struct;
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
    for (const ast::VariantDecl* declaration : program.variants) {
      if (!declaration->type_params.empty()) continue;
      work.push_back({declaration->span.begin, Work::Kind::Variant, declaration});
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
        case Work::Kind::Variant:
          declare_variant(*static_cast<const ast::VariantDecl*>(item.node));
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
    imported_traits_.emplace(id.value(), imported->traits);
    return id;
  }

  // Layout of a public type declared by this unit, for another unit's import resolver.
  [[nodiscard]] std::optional<ImportedTypeLayout> exported_layout(
      std::string_view name) const {
    const auto found = exported_.find(std::string(name));
    if (found == exported_.end()) return std::nullopt;
    const TypeInfo& info = types_.info(found->second);
    return ImportedTypeLayout{std::string(name), info.bits, info.align,
                              types_.kind(found->second) == TypeKind::Class,
                              trait_bits(found->second)};
  }

  // Layout of a public generic instance, with arguments reduced to layout facts. The template
  // is instantiated in this unit's own table with opaque argument stand-ins.
  [[nodiscard]] std::optional<ImportedTypeLayout> exported_generic_layout(
      std::string_view name, const std::vector<ImportedTypeArg>& arguments) {
    if (exported_generic_interfaces_.contains(std::string(name))) {
      const std::string interface_name(name);
      const TypeId id =
          types_.interface_type(key_prefix_ + interface_name, interface_name);
      const TypeInfo& info = types_.info(id);
      return ImportedTypeLayout{interface_name, info.bits, info.align, false,
                                trait_bits(id)};
    }
    if (exported_templates_.find(std::string(name)) == exported_templates_.end()) {
      return std::nullopt;
    }
    std::vector<TypeId> ids;
    ids.reserve(arguments.size());
    for (const ImportedTypeArg& argument : arguments) {
      std::string key = key_prefix_ + "$arg$" + std::to_string(argument.bits) + ":" +
                        std::to_string(argument.align) + (argument.is_class ? ":c" : ":s") +
                        ":" + std::to_string(argument.traits);
      const TypeId argument_id =
          types_.opaque_type(key, "<argument>", argument.bits, argument.align,
                             argument.is_class);
      imported_traits_[argument_id.value()] = argument.traits;
      ids.push_back(argument_id);
    }
    const auto instance = instantiate(name, ids, {});
    if (!instance.has_value()) return std::nullopt;
    const TypeInfo& info = types_.info(*instance);
    return ImportedTypeLayout{std::string(name), info.bits, info.align,
                              types_.kind(*instance) == TypeKind::Class,
                              trait_bits(*instance)};
  }

  // Resolves a directive type reference: named/generic/function base, qualifiers, and declarators.
  [[nodiscard]] std::optional<TypeId> resolve_ref(const DirectiveTypeRef& type) {
    std::optional<TypeId> base;
    if (type.is_function_type) {
      if (type.function_signature.empty()) return std::nullopt;
      std::vector<TypeId> params;
      std::vector<CallableParamMode> param_modes;
      for (std::size_t i = 0; i + 1 < type.function_signature.size(); ++i) {
        const auto param = resolve_ref(type.function_signature[i]);
        if (!param.has_value()) return std::nullopt;
        params.push_back(*param);
        const int mode = i < type.function_param_modes.size() ? type.function_param_modes[i] : 0;
        param_modes.push_back(mode == 1 ? CallableParamMode::Ref
                                        : (mode == 2 ? CallableParamMode::ConstRef
                                                     : CallableParamMode::Value));
      }
      const auto result = resolve_ref(type.function_signature.back());
      if (!result.has_value()) return std::nullopt;
      base = type.is_delegate
                 ? types_.delegate_type(params, *result, type.is_function_unsafe,
                                        type.is_function_noexcept, param_modes)
                 : types_.function_pointer_type(params, *result, type.is_function_unsafe,
                                                type.is_function_noexcept, param_modes);
    } else if (type.name == "Elements" && !type.type_args.empty()) {
      if (type.type_args.size() != 1 ||
          (!type.is_value_arg.empty() && type.is_value_arg.front())) {
        return std::nullopt;
      }
      const auto element = resolve_ref(type.type_args.front());
      if (!element.has_value()) return std::nullopt;
      base = types_.elements_type(*element);
    } else if (type.type_args.empty()) {
      base = find(type.name);
    } else {
      std::vector<TypeId> arguments;
      std::vector<std::int64_t> values;
      for (std::size_t i = 0; i < type.type_args.size(); ++i) {
        if (i < type.is_value_arg.size() && type.is_value_arg[i]) {
          values.push_back(i < type.value_args.size() ? type.value_args[i] : 0);
          continue;
        }
        const auto id = resolve_ref(type.type_args[i]);
        if (!id.has_value()) return std::nullopt;
        arguments.push_back(*id);
      }
      base = resolve_generic(type.name, arguments, values);
    }
    if (!base.has_value()) return std::nullopt;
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

  [[nodiscard]] std::optional<bool> evaluate_predicate(std::string_view predicate,
                                                       const DirectiveTypeRef& type) {
    const auto resolved = resolve_ref(type);
    if (!resolved.has_value()) return std::nullopt;
    const TypeId id = *resolved;
    if (!types_.valid(id)) return std::nullopt;
    const TypeId unqualified = types_.unqualified(id);
    bool imported = false;
    if (predicate == "is_class") {
      if (imported_trait(unqualified, kTraitIsClass, imported)) return imported;
      return types_.kind(id) == TypeKind::Class;
    }
    if (predicate == "is_value") {
      if (imported_trait(unqualified, kTraitIsValue, imported)) return imported;
      const TypeKind kind = types_.kind(id);
      return kind != TypeKind::Class && kind != TypeKind::Interface &&
             kind != TypeKind::DynamicInterface && kind != TypeKind::DynamicArray &&
             kind != TypeKind::Void && !types_.is_elements(id);
    }
    if (predicate == "is_reference") {
      if (imported_trait(unqualified, kTraitIsReference, imported)) return imported;
      const TypeKind kind = types_.kind(id);
      return kind == TypeKind::Class || kind == TypeKind::Interface ||
             kind == TypeKind::DynamicInterface || kind == TypeKind::DynamicArray;
    }
    if (predicate == "is_const") {
      if (imported_trait(unqualified, kTraitIsConst, imported)) return imported;
      return types_.is_const_decl(id);
    }
    std::unordered_set<std::uint32_t> seen;
    if (predicate == "is_pod") return trait_is_pod(id, seen);
    if (predicate == "copyable") return trait_copyable(id, seen);
    if (predicate == "movable") return trait_movable(id, seen);
    if (predicate == "has_default") return trait_has_default(id, seen);
    if (predicate == "nothrow_moveable") return trait_nothrow_moveable(id, seen);
    if (predicate == "nothrow_default") return trait_nothrow_default(id, seen);
    if (predicate == "nothrow_assignable") return trait_nothrow_assignable(id, seen);
    if (predicate == "packed_safe") return trait_packed_safe(id, false, seen);
    if (predicate == "union_member_safe") return trait_packed_safe(id, true, seen);
    if (predicate == "sendable") return trait_sendable(id, seen);
    if (predicate == "shareable") return trait_shareable(id, seen);
    if (predicate == "const_shareable") return trait_shareable(id, seen);
    if (predicate == "atomic_scalar" || predicate == "atomic_integer") {
      if (types_.is_const(id)) return false;
      const TypeKind kind = types_.kind(id);
      const bool integer = kind == TypeKind::Byte || kind == TypeKind::Char ||
                           kind == TypeKind::Short || kind == TypeKind::UShort ||
                           kind == TypeKind::Int || kind == TypeKind::UInt ||
                           kind == TypeKind::Long || kind == TypeKind::ULong;
      if (predicate == "atomic_integer") return integer;
      return integer || kind == TypeKind::Bool || kind == TypeKind::Pointer;
    }
    return std::nullopt;
  }

  // Instantiates a local template, or asks the import resolver for an imported template's
  // layout and represents the instance as an opaque type in this table.
  [[nodiscard]] std::optional<TypeId> resolve_generic(
      std::string_view name, const std::vector<TypeId>& arguments,
      const std::vector<std::int64_t>& values = {}) {
    if (generic_interfaces_.contains(std::string(name))) {
      const std::string interface_name(name);
      return types_.interface_type(key_prefix_ + interface_name, interface_name);
    }
    if (generic_templates_.find(std::string(name)) != generic_templates_.end()) {
      return instantiate(name, arguments, values);
    }
    if (!values.empty()) return std::nullopt;
    if (!import_generic_resolver_) return std::nullopt;
    std::vector<ImportedTypeArg> layouts;
    layouts.reserve(arguments.size());
    for (const TypeId argument : arguments) {
      const TypeInfo& info = types_.info(argument);
      layouts.push_back({info.bits, info.align, types_.kind(argument) == TypeKind::Class,
                         trait_bits(argument)});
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
    imported_traits_.emplace(id.value(), imported->traits);
    return id;
  }

 private:
  [[nodiscard]] bool imported_trait(TypeId id, std::uint32_t bit, bool& out) const {
    const auto found = imported_traits_.find(id.value());
    if (found == imported_traits_.end()) return false;
    out = (found->second & bit) != 0;
    return true;
  }

  [[nodiscard]] bool trait_is_string(TypeId id) const {
    const std::string& name = types_.info(types_.unqualified(id)).name;
    return name == "String" ||
           (name.size() > 7 && name.compare(name.size() - 7, 7, ".String") == 0);
  }

  [[nodiscard]] const HookFacts* hooks_for(TypeId id) const {
    const auto found = hooks_.find(id.value());
    return found == hooks_.end() ? nullptr : &found->second;
  }

  [[nodiscard]] bool field_has_initializer(TypeId owner, std::size_t index) const {
    const auto found = field_defaults_.find(owner.value());
    if (found == field_defaults_.end() || index >= found->second.size()) return true;
    return found->second[index];
  }

  [[nodiscard]] bool trait_is_pod(TypeId id, std::unordered_set<std::uint32_t>& seen) const {
    TypeId type = types_.unqualified(id);
    if (!types_.valid(type) || types_.is_error(type)) return true;
    bool imported = false;
    if (imported_trait(type, kTraitIsPod, imported)) return imported;
    if (types_.is_void(type) || types_.is_elements(type) || trait_is_string(type)) return false;
    if (!seen.insert(type.value()).second) return true;
    switch (types_.kind(type)) {
      case TypeKind::Struct: {
        const TypeInfo& info = types_.info(type);
        if (info.is_nocopy || info.is_nomove) return false;
        if (const HookFacts* hooks = hooks_for(type); hooks != nullptr && hooks->manual()) {
          return false;
        }
        for (const StructField& field : info.fields) {
          if (!trait_is_pod(field.type, seen)) return false;
        }
        return true;
      }
      case TypeKind::Union: {
        for (const StructField& field : types_.info(type).fields) {
          if (!trait_is_pod(field.type, seen)) return false;
        }
        return true;
      }
      case TypeKind::Array: return trait_is_pod(types_.info(type).element, seen);
      case TypeKind::Enum:
      case TypeKind::Bool:
      case TypeKind::Byte:
      case TypeKind::Char:
      case TypeKind::Short:
      case TypeKind::UShort:
      case TypeKind::Int:
      case TypeKind::UInt:
      case TypeKind::Long:
      case TypeKind::ULong:
      case TypeKind::Float:
      case TypeKind::Double:
      case TypeKind::USize:
      case TypeKind::ISize:
      case TypeKind::Pointer:
      case TypeKind::FunctionPointer:
      case TypeKind::TypeInfo: return true;
      default: return false;
    }
  }

  [[nodiscard]] bool trait_copyable(TypeId id,
                                    std::unordered_set<std::uint32_t>& seen) const {
    TypeId type = types_.unqualified(id);
    if (!types_.valid(type) || types_.is_error(type)) return true;
    bool imported = false;
    if (imported_trait(type, kTraitCopyable, imported)) return imported;
    if (types_.is_void(type)) return false;
    if (!seen.insert(type.value()).second) return true;
    switch (types_.kind(type)) {
      case TypeKind::Struct: {
        const TypeInfo& info = types_.info(type);
        if (info.is_nocopy) return false;
        if (const HookFacts* hooks = hooks_for(type); hooks != nullptr && hooks->manual()) {
          return hooks->has_copy_ctor;
        }
        for (const StructField& field : info.fields) {
          const bool ok = types_.kind(field.type) == TypeKind::Array
                              ? trait_copyable(types_.info(field.type).element, seen)
                              : trait_copyable(field.type, seen);
          if (!ok) return false;
        }
        return true;
      }
      case TypeKind::Union: {
        for (const StructField& field : types_.info(type).fields) {
          if (!trait_copyable(field.type, seen)) return false;
        }
        return true;
      }
      case TypeKind::Variant: {
        for (const VariantAlt& alt : types_.info(type).alternatives) {
          for (TypeId payload : alt.payload) {
            if (!trait_copyable(payload, seen)) return false;
          }
        }
        return true;
      }
      case TypeKind::Array: return trait_copyable(types_.info(type).element, seen);
      default: return true;
    }
  }

  [[nodiscard]] bool trait_movable(TypeId id,
                                   std::unordered_set<std::uint32_t>& seen) const {
    TypeId type = types_.unqualified(id);
    if (!types_.valid(type) || types_.is_error(type)) return true;
    bool imported = false;
    if (imported_trait(type, kTraitMovable, imported)) return imported;
    if (types_.is_void(type)) return false;
    if (!seen.insert(type.value()).second) return true;
    switch (types_.kind(type)) {
      case TypeKind::Struct: {
        const TypeInfo& info = types_.info(type);
        if (info.is_nomove) return false;
        if (const HookFacts* hooks = hooks_for(type); hooks != nullptr && hooks->manual()) {
          return hooks->has_move_ctor && hooks->has_move_assign;
        }
        for (const StructField& field : info.fields) {
          if (!trait_movable(field.type, seen)) return false;
        }
        return true;
      }
      case TypeKind::Union: {
        for (const StructField& field : types_.info(type).fields) {
          if (!trait_movable(field.type, seen)) return false;
        }
        return true;
      }
      case TypeKind::Variant: {
        for (const VariantAlt& alt : types_.info(type).alternatives) {
          for (TypeId payload : alt.payload) {
            if (!trait_movable(payload, seen)) return false;
          }
        }
        return true;
      }
      case TypeKind::Array: return trait_movable(types_.info(type).element, seen);
      default: return true;
    }
  }

  [[nodiscard]] bool trait_has_default(TypeId id,
                                       std::unordered_set<std::uint32_t>& seen) const {
    TypeId type = types_.unqualified(id);
    if (!types_.valid(type) || types_.is_error(type)) return true;
    bool imported = false;
    if (imported_trait(type, kTraitHasDefault, imported)) return imported;
    if (types_.is_void(type) || types_.is_elements(type)) return false;
    if (!seen.insert(type.value()).second) return true;
    switch (types_.kind(type)) {
      case TypeKind::Struct: {
        const TypeInfo& info = types_.info(type);
        const HookFacts* hooks = hooks_for(type);
        if (hooks != nullptr && hooks->has_user_ctor) return hooks->zero_arg_ctor;
        if (hooks != nullptr && hooks->manual()) return false;
        for (std::size_t i = 0; i < info.fields.size(); ++i) {
          const StructField& field = info.fields[i];
          if (field.is_const && !field_has_initializer(type, i)) return false;
          if (!field_has_initializer(type, i) && !trait_has_default(field.type, seen)) {
            return false;
          }
        }
        return true;
      }
      case TypeKind::Class: {
        const HookFacts* hooks = hooks_for(type);
        if (hooks == nullptr) return true;
        if (hooks->has_user_ctor) return hooks->zero_arg_ctor;
        for (std::size_t i = 0; i < types_.info(type).fields.size(); ++i) {
          const StructField& field = types_.info(type).fields[i];
          if (!field_has_initializer(type, i) && !trait_has_default(field.type, seen)) {
            return false;
          }
        }
        return true;
      }
      case TypeKind::Interface:
      case TypeKind::DynamicInterface:
      case TypeKind::Weak: return false;
      case TypeKind::Union: return true;
      case TypeKind::Variant: {
        const auto& alternatives = types_.info(type).alternatives;
        if (alternatives.empty()) return true;
        for (TypeId payload : alternatives.front().payload) {
          if (!trait_has_default(payload, seen)) return false;
        }
        return true;
      }
      case TypeKind::Array: return trait_has_default(types_.info(type).element, seen);
      default: return true;
    }
  }

  [[nodiscard]] bool trait_nothrow_moveable(
      TypeId id, std::unordered_set<std::uint32_t>& seen) const {
    TypeId type = types_.unqualified(id);
    if (!types_.valid(type) || types_.is_error(type)) return true;
    bool imported = false;
    if (imported_trait(type, kTraitNothrowMoveable, imported)) return imported;
    {
      std::unordered_set<std::uint32_t> inner;
      if (!trait_movable(type, inner)) return false;
      if (trait_is_pod(type, inner)) return true;
    }
    if (!seen.insert(type.value()).second) return true;
    switch (types_.kind(type)) {
      case TypeKind::Struct: {
        const HookFacts* hooks = hooks_for(type);
        if (hooks != nullptr && hooks->manual()) {
          return hooks->has_move_ctor && hooks->has_move_assign &&
                 hooks->move_ctor_noexcept && hooks->move_assign_noexcept;
        }
        for (const StructField& field : types_.info(type).fields) {
          if (!trait_nothrow_moveable(field.type, seen)) return false;
        }
        return true;
      }
      case TypeKind::Union: {
        for (const StructField& field : types_.info(type).fields) {
          if (!trait_nothrow_moveable(field.type, seen)) return false;
        }
        return true;
      }
      case TypeKind::Variant: {
        for (const VariantAlt& alt : types_.info(type).alternatives) {
          for (TypeId payload : alt.payload) {
            if (!trait_nothrow_moveable(payload, seen)) return false;
          }
        }
        return true;
      }
      case TypeKind::Array:
        return trait_nothrow_moveable(types_.info(type).element, seen);
      default: return true;
    }
  }

  [[nodiscard]] bool trait_nothrow_default(
      TypeId id, std::unordered_set<std::uint32_t>& seen) const {
    TypeId type = types_.unqualified(id);
    if (!types_.valid(type) || types_.is_error(type)) return true;
    bool imported = false;
    if (imported_trait(type, kTraitNothrowDefault, imported)) return imported;
    {
      std::unordered_set<std::uint32_t> inner;
      if (!trait_has_default(type, inner)) return false;
      if (trait_is_pod(type, inner)) return true;
    }
    if (!seen.insert(type.value()).second) return true;
    switch (types_.kind(type)) {
      case TypeKind::Struct: {
        const HookFacts* hooks = hooks_for(type);
        if (hooks != nullptr && hooks->manual()) {
          return hooks->has_user_ctor && hooks->zero_arg_ctor &&
                 hooks->zero_arg_ctor_noexcept;
        }
        for (const StructField& field : types_.info(type).fields) {
          if (!trait_nothrow_default(field.type, seen)) return false;
        }
        return true;
      }
      case TypeKind::Class: return false;
      case TypeKind::Union: {
        for (const StructField& field : types_.info(type).fields) {
          if (!trait_nothrow_default(field.type, seen)) return false;
        }
        return true;
      }
      case TypeKind::Variant: {
        const auto& alternatives = types_.info(type).alternatives;
        if (alternatives.empty()) return true;
        for (TypeId payload : alternatives.front().payload) {
          if (!trait_nothrow_default(payload, seen)) return false;
        }
        return true;
      }
      case TypeKind::Array: return trait_nothrow_default(types_.info(type).element, seen);
      case TypeKind::Interface:
      case TypeKind::DynamicInterface:
      case TypeKind::Weak: return false;
      default: return true;
    }
  }

  [[nodiscard]] bool trait_nothrow_assignable(
      TypeId id, std::unordered_set<std::uint32_t>& seen) const {
    TypeId type = types_.unqualified(id);
    if (!types_.valid(type) || types_.is_error(type)) return true;
    bool imported = false;
    if (imported_trait(type, kTraitNothrowAssignable, imported)) return imported;
    {
      std::unordered_set<std::uint32_t> inner;
      if (trait_is_pod(type, inner)) return true;
    }
    if (!seen.insert(type.value()).second) return true;
    switch (types_.kind(type)) {
      case TypeKind::Struct: {
        const HookFacts* hooks = hooks_for(type);
        if (hooks != nullptr && hooks->manual()) {
          return hooks->has_copy_assign && hooks->has_move_assign &&
                 hooks->copy_assign_noexcept && hooks->move_assign_noexcept;
        }
        if (types_.info(type).is_nomove) return false;
        for (const StructField& field : types_.info(type).fields) {
          if (!trait_nothrow_assignable(field.type, seen)) return false;
        }
        return true;
      }
      case TypeKind::Union: {
        for (const StructField& field : types_.info(type).fields) {
          if (!trait_nothrow_assignable(field.type, seen)) return false;
        }
        return true;
      }
      case TypeKind::Variant: {
        for (const VariantAlt& alt : types_.info(type).alternatives) {
          for (TypeId payload : alt.payload) {
            if (!trait_nothrow_assignable(payload, seen)) return false;
          }
        }
        return true;
      }
      case TypeKind::Array:
        return trait_nothrow_assignable(types_.info(type).element, seen);
      default: return true;
    }
  }

  [[nodiscard]] bool trait_packed_safe(TypeId id, bool allow_explicit_align,
                                       std::unordered_set<std::uint32_t>& seen) const {
    TypeId type = types_.unqualified(id);
    if (!types_.valid(type)) return false;
    bool imported = false;
    if (imported_trait(type, allow_explicit_align ? kTraitUnionMemberSafe : kTraitPackedSafe,
                       imported)) {
      return imported;
    }
    if (types_.is_elements(type)) return false;
    switch (types_.kind(type)) {
      case TypeKind::Error:
      case TypeKind::Void:
      case TypeKind::Null:
      case TypeKind::Bool:
      case TypeKind::Byte:
      case TypeKind::Char:
      case TypeKind::Short:
      case TypeKind::UShort:
      case TypeKind::Int:
      case TypeKind::UInt:
      case TypeKind::Long:
      case TypeKind::ULong:
      case TypeKind::Float:
      case TypeKind::Double:
      case TypeKind::USize:
      case TypeKind::ISize:
      case TypeKind::Enum:
      case TypeKind::Pointer:
      case TypeKind::FunctionPointer:
      case TypeKind::TypeInfo: return true;
      case TypeKind::Array:
        return trait_packed_safe(types_.info(type).element, allow_explicit_align, seen);
      case TypeKind::Struct:
      case TypeKind::Union: {
        if (!types_.is_complete(type)) return false;
        if (!seen.insert(type.value()).second) return true;
        const TypeInfo& info = types_.info(type);
        if (!allow_explicit_align && info.explicit_align && info.align > 1) return false;
        if (const HookFacts* hooks = hooks_for(type); hooks != nullptr && hooks->manual()) {
          return false;
        }
        for (const StructField& field : info.fields) {
          if (!trait_packed_safe(field.type, allow_explicit_align, seen)) return false;
        }
        return true;
      }
      default: return false;
    }
  }

  [[nodiscard]] bool trait_sendable(TypeId id,
                                    std::unordered_set<std::uint32_t>& seen) const {
    TypeId type = types_.unqualified(id);
    if (!types_.valid(type) || types_.is_error(type)) return true;
    bool imported = false;
    if (imported_trait(type, kTraitSendable, imported)) return imported;
    if (trait_is_string(type)) return true;
    if (!seen.insert(type.value()).second) return true;
    switch (types_.kind(type)) {
      case TypeKind::Struct:
      case TypeKind::Union: {
        for (const StructField& field : types_.info(type).fields) {
          if (!trait_sendable(field.type, seen)) return false;
        }
        return true;
      }
      case TypeKind::Variant: {
        for (const VariantAlt& alt : types_.info(type).alternatives) {
          for (TypeId payload : alt.payload) {
            if (!trait_sendable(payload, seen)) return false;
          }
        }
        return true;
      }
      case TypeKind::Array: return trait_sendable(types_.info(type).element, seen);
      case TypeKind::Class:
      case TypeKind::Interface:
      case TypeKind::DynamicInterface:
      case TypeKind::DynamicArray:
      case TypeKind::Weak:
      case TypeKind::Void: return false;
      default: return true;
    }
  }

  [[nodiscard]] bool trait_shareable(TypeId id,
                                     std::unordered_set<std::uint32_t>& seen) const {
    TypeId type = types_.unqualified(id);
    if (!types_.valid(type) || types_.is_error(type)) return true;
    bool imported = false;
    if (imported_trait(type, kTraitShareable, imported)) return imported;
    if (trait_is_string(type)) return true;
    if (types_.kind(type) == TypeKind::Class && !types_.info(type).is_shared) {
      return false;
    }
    if (!seen.insert(type.value()).second) return true;
    switch (types_.kind(type)) {
      case TypeKind::Struct:
      case TypeKind::Union: {
        for (const StructField& field : types_.info(type).fields) {
          if (!trait_shareable(field.type, seen)) return false;
        }
        return true;
      }
      case TypeKind::Variant: {
        for (const VariantAlt& alt : types_.info(type).alternatives) {
          for (TypeId payload : alt.payload) {
            if (!trait_shareable(payload, seen)) return false;
          }
        }
        return true;
      }
      case TypeKind::Array: return trait_shareable(types_.info(type).element, seen);
      case TypeKind::Interface:
      case TypeKind::DynamicInterface:
      case TypeKind::DynamicArray:
      case TypeKind::Weak:
      case TypeKind::Void: return false;
      default: return true;
    }
  }

  [[nodiscard]] std::uint32_t trait_bits(TypeId id) const {
    const auto imported = imported_traits_.find(id.value());
    if (imported != imported_traits_.end()) return imported->second;
    const TypeId type = types_.unqualified(id);
    if (!types_.valid(type)) return 0;
    std::uint32_t bits = 0;
    const TypeKind kind = types_.kind(type);
    if (kind != TypeKind::Class && kind != TypeKind::Interface &&
        kind != TypeKind::DynamicInterface && kind != TypeKind::DynamicArray &&
        kind != TypeKind::Void && !types_.is_elements(type)) {
      bits |= kTraitIsValue;
    }
    if (kind == TypeKind::Class || kind == TypeKind::Interface ||
        kind == TypeKind::DynamicInterface || kind == TypeKind::DynamicArray) {
      bits |= kTraitIsReference;
    }
    if (kind == TypeKind::Class) bits |= kTraitIsClass;
    if (types_.is_const_decl(type)) bits |= kTraitIsConst;
    std::unordered_set<std::uint32_t> seen;
    if (trait_is_pod(type, seen)) bits |= kTraitIsPod;
    seen.clear();
    if (trait_copyable(type, seen)) bits |= kTraitCopyable;
    seen.clear();
    if (trait_movable(type, seen)) bits |= kTraitMovable;
    seen.clear();
    if (trait_has_default(type, seen)) bits |= kTraitHasDefault;
    seen.clear();
    if (trait_nothrow_moveable(type, seen)) bits |= kTraitNothrowMoveable;
    seen.clear();
    if (trait_nothrow_default(type, seen)) bits |= kTraitNothrowDefault;
    seen.clear();
    if (trait_nothrow_assignable(type, seen)) bits |= kTraitNothrowAssignable;
    seen.clear();
    if (trait_packed_safe(type, false, seen)) bits |= kTraitPackedSafe;
    seen.clear();
    if (trait_packed_safe(type, true, seen)) bits |= kTraitUnionMemberSafe;
    seen.clear();
    if (trait_sendable(type, seen)) bits |= kTraitSendable;
    seen.clear();
    if (trait_shareable(type, seen)) bits |= kTraitShareable | kTraitConstShareable;
    return bits;
  }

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

  static std::vector<bool> field_init_flags(const std::vector<ast::FieldDecl>& fields) {
    std::vector<bool> flags;
    flags.reserve(fields.size());
    for (const ast::FieldDecl& field : fields) {
      flags.push_back(field.is_anonymous_union || field.default_init != nullptr);
    }
    return flags;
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
    hooks_[found->second.value()] = collect_hooks(declaration);
    field_defaults_[found->second.value()] = field_init_flags(declaration.fields);
    if (declaration.is_const_decl) types_.mark_const_decl(found->second);
  }

  void complete_union(const ast::UnionDecl& declaration) {
    const std::string name(interner_.view(declaration.name));
    const auto found = named_.find(name);
    if (found == named_.end()) return;
    std::vector<StructFieldSpec> fields;
    if (!build_fields(declaration.fields, fields)) return;
    if (!layout_resolved(declaration.layout)) return;
    types_.complete_union(found->second, fields, declaration.layout.packed,
                          declaration.layout.align, declaration.is_unsafe);
    hooks_.emplace(found->second.value(), HookFacts{});
    field_defaults_[found->second.value()] = field_init_flags(declaration.fields);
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
        bool known = false;
        switch (types_.kind(*resolved)) {
          case TypeKind::Byte:
          case TypeKind::Char:
          case TypeKind::Short:
          case TypeKind::UShort:
          case TypeKind::Int:
          case TypeKind::UInt:
          case TypeKind::Long:
          case TypeKind::ULong: underlying = *resolved; known = true; break;
          default: break;
        }
        if (!known) {
          // An imported/opaque alias to an integer scalar keeps only its width facts here;
          // map the width back to the matching integer type so sizeof(E) follows the alias.
          const TypeInfo& info = types_.info(*resolved);
          if (info.is_complete || info.bits != 0) {
            if (info.bits == 8) underlying = types_.byte_type();
            else if (info.bits == 16) underlying = types_.short_type();
            else if (info.bits == 32) underlying = types_.int_type();
            else if (info.bits == 64) underlying = types_.long_type();
          }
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

  void declare_variant(const ast::VariantDecl& declaration) {
    const std::string name(interner_.view(declaration.name));
    std::vector<VariantAlt> alternatives;
    for (const ast::VariantAltDecl& alt : declaration.alternatives) {
      VariantAlt built;
      built.name = std::string(interner_.view(alt.name));
      for (const ast::TypeExpr* payload : alt.payload) {
        const auto id = payload != nullptr ? lower(*payload) : std::nullopt;
        if (!id.has_value()) return;
        built.payload.push_back(*id);
      }
      alternatives.push_back(std::move(built));
    }
    const TypeId id = types_.variant_type(key_prefix_ + name, name, alternatives);
    named_.emplace(name, id);
    if (exports(declaration.visibility)) exported_.emplace(name, id);
  }

  [[nodiscard]] std::optional<std::int64_t> eval_length(const ast::Expr& expr) const {
    switch (expr.kind) {
      case ast::NodeKind::IntLiteral: {
        const auto& literal = static_cast<const ast::IntLiteral&>(expr);
        return static_cast<std::int64_t>(literal.value);
      }
      case ast::NodeKind::Identifier: {
        const auto& identifier = static_cast<const ast::IdentifierExpr&>(expr);
        const auto found =
            value_bindings_.find(std::string(interner_.view(identifier.name)));
        if (found != value_bindings_.end()) return found->second;
        return std::nullopt;
      }
      case ast::NodeKind::Paren: {
        const auto& paren = static_cast<const ast::ParenExpr&>(expr);
        return paren.inner != nullptr ? eval_length(*paren.inner) : std::nullopt;
      }
      case ast::NodeKind::Unary: {
        const auto& unary = static_cast<const ast::UnaryExpr&>(expr);
        if (unary.operand == nullptr) return std::nullopt;
        const auto value = eval_length(*unary.operand);
        if (!value.has_value()) return std::nullopt;
        if (unary.op == UnaryOp::Negate) return -*value;
        if (unary.op == UnaryOp::Positive) return *value;
        return std::nullopt;
      }
      case ast::NodeKind::Binary: {
        const auto& binary = static_cast<const ast::BinaryExpr&>(expr);
        const auto lhs = binary.lhs != nullptr ? eval_length(*binary.lhs) : std::nullopt;
        const auto rhs = binary.rhs != nullptr ? eval_length(*binary.rhs) : std::nullopt;
        if (!lhs.has_value() || !rhs.has_value()) return std::nullopt;
        switch (binary.op) {
          case BinaryOp::Add: return *lhs + *rhs;
          case BinaryOp::Subtract: return *lhs - *rhs;
          case BinaryOp::Multiply: return *lhs * *rhs;
          case BinaryOp::Divide:
            return *rhs == 0 ? std::nullopt : std::optional<std::int64_t>(*lhs / *rhs);
          case BinaryOp::Remainder:
            return *rhs == 0 ? std::nullopt : std::optional<std::int64_t>(*lhs % *rhs);
          default: return std::nullopt;
        }
      }
      default: return std::nullopt;
    }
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
        } else if (array.rank == 1 && array.length != nullptr) {
          const auto length =
              eval_length(static_cast<const ast::Expr&>(*array.length));
          if (length.has_value() && *length > 0 &&
              static_cast<std::uint64_t>(*length) <=
                  std::numeric_limits<std::uint32_t>::max()) {
            base = types_.array_of(*element, static_cast<std::uint64_t>(*length));
          }
        }
        break;
      }
      case ast::NodeKind::FunctionType: {
        const auto& function = static_cast<const ast::FunctionType&>(expr);
        std::vector<TypeId> params;
        std::vector<CallableParamMode> param_modes;
        for (std::size_t i = 0; i < function.params.size(); ++i) {
          const ast::TypeExpr* param = function.params[i];
          const auto type = param != nullptr ? lower(*param) : std::nullopt;
          if (!type.has_value()) return std::nullopt;
          params.push_back(*type);
          const ast::ParamMode mode =
              i < function.param_modes.size() ? function.param_modes[i]
                                              : ast::ParamMode::Value;
          if (mode == ast::ParamMode::Ref) {
            param_modes.push_back(CallableParamMode::Ref);
          } else if (mode == ast::ParamMode::ConstRef) {
            param_modes.push_back(CallableParamMode::ConstRef);
          } else if (mode == ast::ParamMode::Move) {
            return std::nullopt;
          } else {
            param_modes.push_back(CallableParamMode::Value);
          }
        }
        const auto result =
            function.return_type != nullptr ? lower(*function.return_type) : std::nullopt;
        if (!result.has_value()) return std::nullopt;
        base = function.is_delegate
                   ? types_.delegate_type(params, *result, function.is_unsafe,
                                          function.is_noexcept, param_modes)
                   : types_.function_pointer_type(params, *result, function.is_unsafe,
                                                  function.is_noexcept, param_modes);
        break;
      }
      default: return std::nullopt;
    }
    if (!base.has_value()) return std::nullopt;
    TypeId id = *base;
    if (expr.is_const) id = types_.const_type(id);
    if (expr.is_weak) id = types_.weak_to(id);
    return id;
  }

  // Instantiates a pure type-parameter template. The placeholder is registered before the
  // fields so pointer/weak self-references resolve; a recursive by-value use leaves it
  // incomplete and the caller's has_layout check rejects it.
  [[nodiscard]] std::optional<TypeId> instantiate(std::string_view name,
                                                  const std::vector<TypeId>& arguments,
                                                  const std::vector<std::int64_t>& values) {
    const auto template_found = generic_templates_.find(std::string(name));
    if (template_found == generic_templates_.end() || template_found->second.ambiguous ||
        (template_found->second.struct_decl == nullptr &&
         template_found->second.union_decl == nullptr)) {
      return std::nullopt;
    }
    const GenericTemplateRef& reference = template_found->second;
    const std::vector<InternedString>& type_params = reference.type_params();
    const std::vector<bool>& value_params =
        reference.struct_decl != nullptr ? reference.struct_decl->value_params
                                         : reference.union_decl->value_params;
    std::size_t type_count = 0;
    for (std::size_t i = 0; i < type_params.size(); ++i) {
      if (i >= value_params.size() || !value_params[i]) ++type_count;
    }
    if (arguments.size() != type_count || values.size() != type_params.size() - type_count) {
      return std::nullopt;
    }
    std::string key = key_prefix_ + "$g$";
    key += name;
    for (const TypeId argument : arguments) {
      key += ':';
      key += std::to_string(argument.value());
    }
    for (const std::int64_t value : values) {
      key += ';';
      key += std::to_string(value);
    }
    if (const auto cached = instances_.find(key); cached != instances_.end()) {
      return cached->second;
    }
    if (instance_depth_ >= 256) return std::nullopt;
    ++instance_depth_;
    std::string display(name);
    display += '<';
    {
      std::size_t type_index = 0;
      std::size_t value_index = 0;
      for (std::size_t i = 0; i < type_params.size(); ++i) {
        if (i != 0) display += ", ";
        const bool is_value = i < value_params.size() && value_params[i];
        if (is_value) {
          display += std::to_string(values[value_index++]);
        } else {
          display += types_.name(arguments[type_index++]);
        }
      }
    }
    display += '>';
    const TypeId instance =
        reference.struct_decl != nullptr
            ? types_.declare_aggregate_type(key, display, reference.struct_decl->is_class)
            : types_.declare_union(key, display);
    instances_.emplace(key, instance);
    const auto saved_bindings = bindings_;
    const auto saved_values = value_bindings_;
    {
      std::size_t type_index = 0;
      std::size_t value_index = 0;
      for (std::size_t i = 0; i < type_params.size(); ++i) {
        const bool is_value = i < value_params.size() && value_params[i];
        const std::string param_name(interner_.view(type_params[i]));
        if (is_value) {
          value_bindings_[param_name] = values[value_index++];
        } else {
          bindings_[param_name] = arguments[type_index++];
        }
      }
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
        hooks_[instance.value()] = collect_hooks(declaration);
        field_defaults_[instance.value()] = field_init_flags(declaration.fields);
        if (declaration.is_const_decl) types_.mark_const_decl(instance);
        if (types_.layout_valid(instance) && types_.has_layout(instance)) result = instance;
      }
    } else {
      if (build_fields(reference.union_decl->fields, fields) &&
          layout_resolved(reference.union_decl->layout)) {
        const ast::UnionDecl& declaration = *reference.union_decl;
        types_.complete_union(instance, fields, declaration.layout.packed,
                              declaration.layout.align, declaration.is_unsafe);
        hooks_.emplace(instance.value(), HookFacts{});
        field_defaults_[instance.value()] = field_init_flags(declaration.fields);
        if (types_.layout_valid(instance) && types_.has_layout(instance)) result = instance;
      }
    }
    bindings_ = saved_bindings;
    value_bindings_ = saved_values;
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
  std::unordered_map<std::uint32_t, HookFacts> hooks_;
  std::unordered_map<std::uint32_t, std::vector<bool>> field_defaults_;
  std::unordered_map<std::uint32_t, std::uint32_t> imported_traits_;
  std::unordered_map<std::string, GenericTemplateRef> generic_templates_;
  std::unordered_map<std::string, GenericTemplateRef> exported_templates_;
  std::unordered_set<std::string> generic_interfaces_;
  std::unordered_set<std::string> exported_generic_interfaces_;
  std::unordered_map<std::string, TypeId> instances_;
  std::unordered_map<std::string, TypeId> bindings_;
  std::unordered_map<std::string, std::int64_t> value_bindings_;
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
  DirectiveTypeLayout result{info.bits, info.align};
  if (!type.field.empty()) {
    for (const StructField& field : info.fields) {
      if (field.name == type.field) {
        result.field_offset = field.offset;
        break;
      }
    }
    if (!result.field_offset.has_value()) return std::nullopt;
  }
  return result;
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
struct ImportBindings {
  std::vector<std::string> units;
  std::vector<std::pair<std::string, std::string>> aliases;
};

ImportCandidates import_candidates(
    const std::unordered_map<std::string, std::unique_ptr<LayoutProbe>>& units,
    const ImportBindings& bindings, std::string_view name) {
  ImportCandidates result;
  result.type_name = std::string(name);
  if (const std::size_t dot = result.type_name.rfind('.'); dot != std::string::npos) {
    const std::string prefix = result.type_name.substr(0, dot);
    result.type_name = result.type_name.substr(dot + 1);
    const auto resolved =
        unit_name::resolve_qualifier(prefix, bindings.aliases, bindings.units);
    if (resolved.kind != unit_name::QualifierResolution::Kind::Unique) return result;
    const std::string& target = resolved.targets.front();
    const auto found = units.find(target);
    if (found != units.end()) result.probes.push_back({found->second.get(), target});
    return result;
  }
  for (const std::string& use : bindings.units) {
    const auto found = units.find(use);
    if (found == units.end()) continue;
    bool duplicate = false;
    for (const ImportCandidate& existing : result.probes) {
      if (existing.unit_name == use) {
        duplicate = true;
        break;
      }
    }
    if (!duplicate) result.probes.push_back({found->second.get(), use});
  }
  return result;
}

bool is_prelude_unit(std::string_view name) {
  for (std::string_view prelude : kPreludeUnitNames) {
    if (name == prelude) return true;
  }
  return false;
}

// Internal to this translation unit: resolves a non-generic name against a unit's direct
// imports. An unqualified name must be exported by exactly one direct import; imported
// non-prelude units take precedence over implicit prelude units (15 S15.5.R02).
std::optional<ImportedTypeLayout> resolve_imported_layout(
    const std::unordered_map<std::string, std::unique_ptr<LayoutProbe>>& units,
    const ImportBindings& bindings, std::string_view name) {
  const ImportCandidates candidates = import_candidates(units, bindings, name);
  std::optional<ImportedTypeLayout> result;
  bool result_is_prelude = false;
  for (const ImportCandidate& candidate : candidates.probes) {
    const auto layout = candidate.probe->exported_layout(candidates.type_name);
    if (!layout.has_value()) continue;
    const bool candidate_is_prelude = is_prelude_unit(candidate.unit_name);
    const ImportedTypeLayout imported{candidate.unit_name + "." + candidates.type_name,
                                      layout->bits, layout->align, layout->is_class,
                                      layout->traits};
    if (!result.has_value()) {
      result = imported;
      result_is_prelude = candidate_is_prelude;
    } else if (candidate_is_prelude && !result_is_prelude) {
      continue;
    } else if (!candidate_is_prelude && result_is_prelude) {
      result = imported;
      result_is_prelude = false;
    } else {
      return std::nullopt;  // ambiguous unqualified name
    }
  }
  return result;
}

// Internal to this translation unit: resolves a generic instance against a unit's direct
// imports, instantiating in the exporting unit with layout-only argument stand-ins.
std::optional<ImportedTypeLayout> resolve_imported_generic(
    const std::unordered_map<std::string, std::unique_ptr<LayoutProbe>>& units,
    const ImportBindings& bindings, std::string_view name,
    const std::vector<ImportedTypeArg>& arguments) {
  const ImportCandidates candidates = import_candidates(units, bindings, name);
  std::optional<ImportedTypeLayout> result;
  bool result_is_prelude = false;
  for (const ImportCandidate& candidate : candidates.probes) {
    const auto layout =
        candidate.probe->exported_generic_layout(candidates.type_name, arguments);
    if (!layout.has_value()) continue;
    const bool candidate_is_prelude = is_prelude_unit(candidate.unit_name);
    std::string qualified =
        candidate.unit_name + "." + candidates.type_name + "<";
    for (std::size_t i = 0; i < arguments.size(); ++i) {
      if (i > 0) qualified += ",";
      qualified += std::to_string(arguments[i].bits) + "/" +
                   std::to_string(arguments[i].align) + (arguments[i].is_class ? "c" : "s") +
                   "/" + std::to_string(arguments[i].traits);
    }
    qualified += ">";
    ImportedTypeLayout imported{std::move(qualified), layout->bits, layout->align,
                                layout->is_class, layout->traits};
    if (!result.has_value()) {
      result = std::move(imported);
      result_is_prelude = candidate_is_prelude;
    } else if (candidate_is_prelude && !result_is_prelude) {
      continue;
    } else if (!candidate_is_prelude && result_is_prelude) {
      result = std::move(imported);
      result_is_prelude = false;
    } else {
      return std::nullopt;  // ambiguous unqualified name
    }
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
  std::vector<std::string> current_used_units;
  std::vector<std::pair<std::string, std::string>> current_aliases;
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
  TargetInfo target;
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
    const DirectiveImportedUnits& units,
    const std::vector<std::string>& current_used_units,
    const std::vector<std::pair<std::string, std::string>>& current_aliases) {
  Impl& impl = *impl_;
  std::vector<std::string> unit_names;
  unit_names.reserve(units.size());
  for (const DirectiveImportedUnit& unit : units) unit_names.push_back(unit.name);
  const bool hit = impl.cache != nullptr && impl.cache->file == prefix.file &&
                   impl.cache->token_count == prefix.tokens.size() &&
                   impl.cache->imported == imported_types &&
                   impl.cache->unit_names == unit_names &&
                   impl.cache->current_used_units == current_used_units &&
                   impl.cache->current_aliases == current_aliases;
  if (!hit) {
    // INVARIANT: the key is the exact prefix snapshot. A different end (earlier or later) or a
    // different import view rebuilds, so a cached later prefix can never answer an earlier
    // directive (S18.5.R03).
    auto cached = std::make_unique<CachedPrefix>(impl.target);
    cached->file = prefix.file;
    cached->token_count = prefix.tokens.size();
    cached->imported = imported_types;
    cached->unit_names = unit_names;
    cached->current_used_units = current_used_units;
    cached->current_aliases = current_aliases;
    Parser parser(prefix, impl.sources, impl.interner, cached->quiet, impl.max_nesting,
                  imported_types);
    cached->program = parser.parse_program();
    cached->parse_ok = !cached->quiet.has_errors();
    const auto make_bindings = [](const ast::Program& program,
                                  const std::vector<std::string>& used_units,
                                  const std::vector<std::pair<std::string, std::string>>&
                                      aliases) {
      ImportBindings bindings;
      if (!used_units.empty()) {
        bindings.units = used_units;
        bindings.aliases = aliases;
        return bindings;
      }
      // Fallback for prefix programs parsed outside the loader: use written names.
      for (const ast::UseDecl& use : program.uses) {
        bindings.units.push_back(use.name);
        if (!use.alias.empty()) bindings.aliases.emplace_back(use.alias, use.name);
      }
      return bindings;
    };
    if (cached->parse_ok) {
      // The loader's view is in dependency order: each unit's probes already exist when its
      // dependents are built.
      for (const DirectiveImportedUnit& unit : units) {
        const auto* program = static_cast<const ast::Program*>(unit.program);
        if (program == nullptr) continue;
        ImportBindings bindings =
            make_bindings(*program, unit.used_unit_names, unit.aliases);
        for (std::string_view prelude : kPreludeUnitNames) {
          if (unit.name != prelude &&
              std::find(bindings.units.begin(), bindings.units.end(), prelude) ==
                  bindings.units.end()) {
            bindings.units.emplace_back(prelude);
          }
        }
        auto* units_map = &cached->units;
        auto import_resolver = [units_map, bindings](std::string_view name) {
          return resolve_imported_layout(*units_map, bindings, name);
        };
        auto import_generic = [units_map, bindings](
                                  std::string_view name,
                                  const std::vector<ImportedTypeArg>& arguments) {
          return resolve_imported_generic(*units_map, bindings, name, arguments);
        };
        auto probe = std::make_unique<LayoutProbe>(
            impl.interner, cached->types, "$u$" + unit.name + ".",
            std::move(import_resolver), std::move(import_generic));
        probe->run(*program);
        cached->units.emplace(unit.name, std::move(probe));
      }
      ImportBindings current_bindings =
          make_bindings(cached->program, current_used_units, current_aliases);
      for (std::string_view prelude : kPreludeUnitNames) {
        if (cached->program.unit_name != prelude &&
            std::find(current_bindings.units.begin(), current_bindings.units.end(),
                      prelude) == current_bindings.units.end()) {
          current_bindings.units.emplace_back(prelude);
        }
      }
      auto* units_map = &cached->units;
      auto import_resolver = [units_map, current_bindings](std::string_view name) {
        return resolve_imported_layout(*units_map, current_bindings, name);
      };
      auto import_generic = [units_map, current_bindings](
                                std::string_view name,
                                const std::vector<ImportedTypeArg>& arguments) {
        return resolve_imported_generic(*units_map, current_bindings, name, arguments);
      };
      cached->current = std::make_unique<LayoutProbe>(
          impl.interner, cached->types, "", std::move(import_resolver),
          std::move(import_generic));
      cached->current->run(cached->program);
    }
    impl.cache = std::move(cached);
  }
  if (!impl.cache->parse_ok || impl.cache->current == nullptr) return std::nullopt;
  if (!type.predicate.empty()) {
    const auto value = impl.cache->current->evaluate_predicate(type.predicate, type);
    if (!value.has_value()) return std::nullopt;
    DirectiveTypeLayout result;
    result.predicate = *value;
    return result;
  }
  return resolve_from_probe(*impl.cache->current, impl.cache->types, type);
}

std::optional<DirectiveTypeLayout> resolve_directive_type(
    const DirectiveTypeRef& type, const TokenStream& prefix,
    const std::vector<std::string>& imported_types, const SourceManager& sources,
    StringInterner& interner, const TargetInfo& target, std::uint32_t max_nesting) {
  DirectiveLayoutResolver resolver(sources, interner, target, max_nesting);
  return resolver.resolve(type, prefix, imported_types, {}, {}, {});
}

}  // namespace muc
