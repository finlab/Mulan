// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the canonical type table: builtin types, pointers, arrays, sizes, conversions
// not:       user-defined type layout (aggregates land with their chapters) or ABI lowering
// pass:      types onwards
// concept:   type

#pragma once

#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "base/id.hpp"
#include "config/target_info.hpp"
#include "source/span.hpp"

namespace muc {

enum class TypeKind : std::uint8_t {
  Error = 0,
  Void,
  Bool,
  Byte,
  Char,
  Short,
  UShort,
  Int,
  UInt,
  Long,
  ULong,
  Float,
  Double,
  USize,
  ISize,
  Null,
  Pointer,
  Array,
  Struct,
  Enum,
  Union,
  Variant,
  Class,
  Interface,
  DynamicInterface,
  Self,
  FunctionPointer,
  Delegate,
  DynamicArray,
  Weak,
  Const,
  Inference,
  TypeInfo,
};

struct VariantAlt {
  std::string name;
  std::vector<TypeId> payload;
  std::vector<std::uint32_t> payload_offsets;  // relative to the payload area
};

struct StructFieldSpec {
  std::string name;
  TypeId type;
  bool is_private = false;
  bool is_weak = false;
  bool is_const = false;
};

struct StructField {
  std::string name;
  TypeId type;
  std::uint32_t offset = 0;  // bytes from the start of the struct
  bool is_private = false;
  bool is_weak = false;
  bool is_const = false;
};

struct EnumVariant {
  std::string name;
  std::int64_t value = 0;
};

enum class CallableParamMode : std::uint8_t { Value = 0, Ref = 1, ConstRef = 2 };

struct TypeInfo {
  TypeKind kind = TypeKind::Error;
  std::uint64_t bits = 0;   // storage width in bits; 0 for void/null/error
  std::uint32_t align = 1;  // bytes
  TypeId element;           // pointer/array element
  std::uint64_t length = 0; // array length (static arrays only)
  std::string name;
  std::vector<StructField> fields;    // Struct/Union
  std::vector<EnumVariant> variants;  // Enum only
  bool packed = false;                // Struct/Union layout
  bool is_nocopy = false;             // Struct declared nocopy
  bool is_nomove = false;             // Struct declared nomove
  std::vector<VariantAlt> alternatives;  // Variant only
  std::uint32_t payload_offset = 0;      // Variant only
  std::uint32_t object_bits = 0;         // Class only: heap object size
  std::uint32_t object_align = 1;        // Class only: heap object alignment
  std::uint32_t borrow_offset = 0;       // Class only: active-borrow word offset (bytes)
  std::uint32_t borrow_bits = 64;        // Class only: borrow count width (32 in 0.1)
  std::uint32_t gate_offset = 0;         // Shared class only: lazy gate slot offset
  bool is_shared = false;                // Shared class: atomic RC + gate slot
  bool is_unsafe_union = false;          // `unsafe union`: raw storage, no automatic lifecycle
  bool is_const_decl = false;            // `const class` / `const struct` (decision 109)
  bool is_complete = true;               // false while an aggregate placeholder awaits fields
  bool is_unsafe = false;                // FunctionPointer only
  bool is_noexcept = false;              // FunctionPointer only
  bool explicit_align = false;           // struct/union declared with align(N)
  bool layout_valid = true;              // false when aggregate layout exceeds stored limits
  bool is_elements = false;              // built-in read-only `Elements<T>` view
  bool is_niche_variant = false;         // Option<nullable type>: null payload = None, no tag
  std::vector<CallableParamMode> param_modes{};  // FunctionPointer/Delegate only; parallel to fields
  TypeId underlying = TypeId{};          // Enum only: underlying integer scalar type
  bool contains_infer = false;           // contains builder-local inference variables
  // Value-nesting depth of the type as stored in this table: aggregates and static array
  // layers count 1 each; pointers, classes, dynamic arrays, and other handles count 0.
  // Walkers that recurse over struct fields / array elements / variant payloads are bounded
  // by this depth (see config/compiler_limits.hpp).
  std::uint32_t value_depth = 0;
  Span decl_span;                        // Enum: declaration site (debug info file attribution)
};

class TypeTable {
 public:
  explicit TypeTable(const TargetInfo& target);

  [[nodiscard]] TypeId error_type() const { return TypeId{static_cast<std::uint32_t>(TypeKind::Error)}; }
  [[nodiscard]] TypeId index_exception_type() const { return index_exception_; }
  [[nodiscard]] TypeId key_exception_type() const { return key_exception_; }
  [[nodiscard]] TypeId null_reference_exception_type() const { return null_reference_exception_; }
  [[nodiscard]] TypeId type_cast_exception_type() const { return type_cast_exception_; }
  [[nodiscard]] TypeId borrow_conflict_exception_type() const { return borrow_conflict_exception_; }
  [[nodiscard]] TypeId weak_exception_type() const { return weak_exception_; }
  [[nodiscard]] TypeId invalid_operation_exception_type() const { return invalid_operation_exception_; }
  [[nodiscard]] TypeId arithmetic_exception_type() const { return arithmetic_exception_; }
  [[nodiscard]] TypeId out_of_memory_exception_type() const { return out_of_memory_exception_; }
  [[nodiscard]] TypeId thread_start_exception_type() const { return thread_start_exception_; }
  [[nodiscard]] TypeId stack_overflow_exception_type() const { return stack_overflow_exception_; }
  [[nodiscard]] TypeId self_type() const { return self_type_; }
  [[nodiscard]] TypeId exception_interface_type() const { return exception_interface_; }
  [[nodiscard]] TypeId void_type() const { return TypeId{static_cast<std::uint32_t>(TypeKind::Void)}; }
  [[nodiscard]] TypeId bool_type() const { return TypeId{static_cast<std::uint32_t>(TypeKind::Bool)}; }
  [[nodiscard]] TypeId byte_type() const { return TypeId{static_cast<std::uint32_t>(TypeKind::Byte)}; }
  [[nodiscard]] TypeId char_type() const { return TypeId{static_cast<std::uint32_t>(TypeKind::Char)}; }
  [[nodiscard]] TypeId short_type() const { return TypeId{static_cast<std::uint32_t>(TypeKind::Short)}; }
  [[nodiscard]] TypeId ushort_type() const { return TypeId{static_cast<std::uint32_t>(TypeKind::UShort)}; }
  [[nodiscard]] TypeId int_type() const { return TypeId{static_cast<std::uint32_t>(TypeKind::Int)}; }
  [[nodiscard]] TypeId uint_type() const { return TypeId{static_cast<std::uint32_t>(TypeKind::UInt)}; }
  [[nodiscard]] TypeId long_type() const { return TypeId{static_cast<std::uint32_t>(TypeKind::Long)}; }
  [[nodiscard]] TypeId ulong_type() const { return TypeId{static_cast<std::uint32_t>(TypeKind::ULong)}; }
  [[nodiscard]] TypeId float_type() const { return TypeId{static_cast<std::uint32_t>(TypeKind::Float)}; }
  [[nodiscard]] TypeId double_type() const { return TypeId{static_cast<std::uint32_t>(TypeKind::Double)}; }
  [[nodiscard]] TypeId usize_type() const { return TypeId{static_cast<std::uint32_t>(TypeKind::USize)}; }
  [[nodiscard]] TypeId isize_type() const { return TypeId{static_cast<std::uint32_t>(TypeKind::ISize)}; }
  [[nodiscard]] TypeId null_type() const { return TypeId{static_cast<std::uint32_t>(TypeKind::Null)}; }
  [[nodiscard]] TypeId type_info_type() const { return type_info_; }

  // Maps a source spelling (`int`, `usize`, ...) to its builtin type; empty for user names.
  [[nodiscard]] std::optional<TypeId> builtin_from(std::string_view name) const;

  // Composite types are interned: equal (element, length) pairs return the same TypeId.
  // The interning cache is mutable, so these are logically const queries.
  TypeId pointer_to(TypeId element) const;
  TypeId weak_to(TypeId element) const;
  TypeId array_of(TypeId element, std::uint64_t length) const;
  // `T[]` is a one-dimensional reference-counted array; its element may be a static array.
  TypeId dynamic_array_of(TypeId element) const;
  // Built-in read-only `Elements<T>` view: a two-word `{T*, isize}` struct-like value.
  TypeId elements_type(TypeId element) const;

  // Registers an aggregate placeholder so self-referential pointer/weak/array fields can
  // resolve the enclosing type name before its layout exists. `complete_struct` /
  // `complete_class` fill in the fields and layout afterwards.
  TypeId declare_aggregate_type(std::string key, std::string display_name, bool is_class) const;
  // Union placeholders: registered before struct/class bodies so a union can name them, then
  // completed once field layouts exist.
  TypeId declare_union(std::string key, std::string display_name) const;
  void complete_union(TypeId id, const std::vector<StructFieldSpec>& fields, bool packed,
                      std::uint32_t explicit_align, bool is_unsafe = false) const;
  void complete_struct(TypeId id, const std::vector<StructFieldSpec>& fields, bool packed,
                       std::uint32_t explicit_align, bool is_nocopy = false,
                       bool is_nomove = false) const;
  void complete_class(TypeId id, const std::vector<StructFieldSpec>& fields,
                      bool is_shared = false) const;
  // Variant counterpart: register an empty placeholder so a payload can refer to the
  // variant being declared, then fill the alternatives.
  TypeId declare_variant(std::string key, std::string display_name) const;
  void complete_variant(TypeId id, const std::vector<VariantAlt>& alternatives) const;
  // Nullable handle-like types whose zero word(s) represent null: class, interface, dynamic
  // interface, dynamic array, delegate, function pointer, pointer, weak.
  [[nodiscard]] bool is_nullable_niche(TypeId id) const;
  [[nodiscard]] bool is_niche_variant(TypeId id) const {
    if (!valid(id)) return false;
    const TypeId base = unqualified(id);
    return valid(base) && kind(base) == TypeKind::Variant &&
           info(base).is_niche_variant;
  }
  // Tagless Option<element> layout: payload storage doubles as the alternative tag (null =
  // None, non-null = Some); sizeof(Option<T>) == sizeof(T).
  TypeId niche_variant_type(std::string key, std::string display_name,
                            const std::vector<VariantAlt>& alternatives,
                            TypeId element) const;
  [[nodiscard]] bool is_complete(TypeId id) const {
    return valid(id) && info(id).is_complete;
  }
  // Storage-layout readiness: builtin scalars and handles have a known width even though only
  // aggregates set `is_complete`; a static array is ready when its element layout is complete,
  // including zero-sized elements (total size 0). This is the predicate for "can this type be
  // laid out?", not "has the aggregate body been completed?".
  [[nodiscard]] bool has_layout(TypeId id) const;
  // Nesting depth of value-shaped aggregates/arrays under `id` (const views follow the
  // underlying type). Bounded for aggregates so recursive type walkers stay shallow.
  [[nodiscard]] std::uint32_t value_depth(TypeId id) const {
    if (!valid(id)) return 0;
    return info(id).value_depth;
  }
  [[nodiscard]] bool layout_valid(TypeId id) const {
    return valid(id) && info(id).layout_valid;
  }
  // Builder-local inference variable (never spelled in source, never reaches final HIR).
  TypeId infer_var(std::string display_name) const;
  [[nodiscard]] bool is_infer(TypeId id) const {
    return valid(id) && kind(id) == TypeKind::Inference;
  }
  [[nodiscard]] bool contains_infer(TypeId id) const {
    return valid(id) && info(id).contains_infer;
  }
  void mark_contains_infer(TypeId id) const;

  // Registers a named struct type with C-style layout (natural alignment, padded size).
  // Re-declaring the same name returns the existing type.
  TypeId struct_type(std::string name, const std::vector<StructFieldSpec>& fields) const;
  TypeId struct_type(std::string name, const std::vector<StructFieldSpec>& fields, bool packed,
                     std::uint32_t explicit_align) const;
  // `key` is unique per registered type; `display_name` is what diagnostics print.
  TypeId struct_type(std::string key, std::string display_name,
                     const std::vector<StructFieldSpec>& fields) const;
  TypeId struct_type(std::string key, std::string display_name,
                     const std::vector<StructFieldSpec>& fields, bool packed,
                     std::uint32_t explicit_align, bool is_nocopy = false,
                     bool is_nomove = false) const;
  // Layout-only stand-in for a type resolved outside this table (directive-time imports): it
  // has no fields; only size/alignment participate in aggregate layout. `is_class` preserves
  // the handle kind so weak/class checks agree with the imported declaration.
  TypeId opaque_type(std::string key, std::string display_name, std::uint64_t bits,
                     std::uint32_t align, bool is_class = false) const;
  TypeId union_type(std::string name, const std::vector<StructFieldSpec>& fields) const;
  TypeId union_type(std::string name, const std::vector<StructFieldSpec>& fields, bool packed,
                    std::uint32_t explicit_align) const;
  TypeId union_type(std::string key, std::string display_name,
                    const std::vector<StructFieldSpec>& fields) const;
  TypeId union_type(std::string key, std::string display_name,
                    const std::vector<StructFieldSpec>& fields, bool packed,
                    std::uint32_t explicit_align) const;
  TypeId variant_type(std::string key, std::string display_name,
                      const std::vector<VariantAlt>& alternatives) const;
  // Re-runs layout completion for variants left incomplete while a payload aggregate was
  // still pending; call after aggregate bodies are complete.
  void refresh_incomplete_variants() const;
  TypeId class_type(std::string name, const std::vector<StructFieldSpec>& fields) const;
  TypeId class_type(std::string key, std::string display_name,
                    const std::vector<StructFieldSpec>& fields) const;
  TypeId interface_type(std::string key, std::string display_name) const;
  TypeId dynamic_interface_type(TypeId interface_type) const;
  TypeId function_pointer_type(const std::vector<TypeId>& params, TypeId return_type,
                               bool is_unsafe = false, bool is_noexcept = false,
                               const std::vector<CallableParamMode>& param_modes = {}) const;
  TypeId delegate_type(const std::vector<TypeId>& params, TypeId return_type,
                       bool is_unsafe = false, bool is_noexcept = false,
                       const std::vector<CallableParamMode>& param_modes = {}) const;
  // Underlying type defaults to `int` when omitted (03 S03.3.R01).
  TypeId enum_type(std::string name,
                   const std::vector<std::pair<std::string, std::int64_t>>& variants) const;
  TypeId enum_type(std::string name,
                   const std::vector<std::pair<std::string, std::int64_t>>& variants,
                   TypeId underlying) const;
  TypeId enum_type(std::string key, std::string display_name,
                   const std::vector<std::pair<std::string, std::int64_t>>& variants) const;
  TypeId enum_type(std::string key, std::string display_name,
                   const std::vector<std::pair<std::string, std::int64_t>>& variants,
                   TypeId underlying) const;
  // Same as above with the declaration site recorded on the type (used by debug info).
  TypeId enum_type(std::string key, std::string display_name,
                   const std::vector<std::pair<std::string, std::int64_t>>& variants,
                   TypeId underlying, Span decl_span) const;
  // `const T`: a distinct type that shares T's layout/ABI. `info`/`kind` resolve to T.
  TypeId const_type(TypeId base) const;
  [[nodiscard]] bool is_const(TypeId id) const {
    return valid(id) && types_[id.value()].kind == TypeKind::Const;
  }
  // Declaration-level readonly type (`const class` / `const struct`, decision 109).
  // `info` resolves a const view, so `is_const_decl(const T)` follows T's declaration.
  [[nodiscard]] bool is_const_decl(TypeId id) const {
    return valid(id) && info(id).is_const_decl;
  }
  void mark_const_decl(TypeId id) const {
    if (valid(id)) types_[id.value()].is_const_decl = true;
  }
  void set_enum_variants(
      TypeId id, const std::vector<std::pair<std::string, std::int64_t>>& variants) const;
  [[nodiscard]] TypeId unqualified(TypeId id) const {
    return is_const(id) ? types_[id.value()].element : id;
  }
  // True when two types differ only by const qualifiers (same representation/ABI).
  [[nodiscard]] bool const_compatible(TypeId a, TypeId b) const;
  [[nodiscard]] std::optional<TypeId> named_type(std::string_view name) const;

  [[nodiscard]] bool valid(TypeId id) const {
    return id.valid() && id.value() < types_.size();
  }
  [[nodiscard]] const TypeInfo& info(TypeId id) const;
  [[nodiscard]] std::string_view name(TypeId id) const;
  [[nodiscard]] TypeKind kind(TypeId id) const;

  [[nodiscard]] bool is_error(TypeId id) const { return kind(id) == TypeKind::Error; }
  [[nodiscard]] bool is_void(TypeId id) const { return kind(id) == TypeKind::Void; }
  [[nodiscard]] bool is_bool(TypeId id) const { return kind(id) == TypeKind::Bool; }
  [[nodiscard]] bool is_integer(TypeId id) const;
  [[nodiscard]] bool is_signed_integer(TypeId id) const;
  [[nodiscard]] bool is_float(TypeId id) const;
  [[nodiscard]] bool is_numeric(TypeId id) const { return is_integer(id) || is_float(id); }
  [[nodiscard]] bool is_pointer(TypeId id) const { return kind(id) == TypeKind::Pointer; }
  [[nodiscard]] bool is_struct(TypeId id) const { return kind(id) == TypeKind::Struct; }
  [[nodiscard]] bool is_union(TypeId id) const { return kind(id) == TypeKind::Union; }
  [[nodiscard]] bool is_variant(TypeId id) const { return kind(id) == TypeKind::Variant; }
  [[nodiscard]] bool is_class(TypeId id) const { return kind(id) == TypeKind::Class; }
  [[nodiscard]] bool is_shared_class(TypeId id) const {
    const TypeId base = unqualified(id);
    return is_class(base) && info(base).is_shared;
  }
  [[nodiscard]] bool is_weak(TypeId id) const { return kind(id) == TypeKind::Weak; }
  [[nodiscard]] bool is_interface(TypeId id) const {
    return kind(id) == TypeKind::Interface;
  }
  [[nodiscard]] bool is_interface_value(TypeId id) const {
    return is_interface(id) || is_dynamic_interface(id);
  }
  [[nodiscard]] bool is_dynamic_array(TypeId id) const {
    return kind(id) == TypeKind::DynamicArray;
  }
  [[nodiscard]] bool is_delegate(TypeId id) const {
    return kind(id) == TypeKind::Delegate;
  }
  [[nodiscard]] bool is_function_pointer(TypeId id) const {
    return kind(id) == TypeKind::FunctionPointer;
  }
  [[nodiscard]] bool is_dynamic_interface(TypeId id) const {
    return kind(id) == TypeKind::DynamicInterface;
  }
  [[nodiscard]] bool is_enum(TypeId id) const { return kind(id) == TypeKind::Enum; }
  // Underlying integer scalar of an enum; returns the type itself for non-enums.
  [[nodiscard]] TypeId enum_underlying(TypeId id) const;
  [[nodiscard]] bool is_signed_enum(TypeId id) const;
  [[nodiscard]] bool is_null(TypeId id) const { return kind(id) == TypeKind::Null; }
  [[nodiscard]] bool is_type_info(TypeId id) const {
    return kind(id) == TypeKind::TypeInfo;
  }
  [[nodiscard]] bool is_elements(TypeId id) const {
    if (!valid(id)) return false;
    const TypeId base = unqualified(id);
    return valid(base) && types_[base.value()].is_elements;
  }

  // Whether a value of this type transitively owns managed handles (class/interface/weak/
  // delegate/dynamic array) inside variant payloads, struct fields, or array elements.
  // Whole-value lifecycle (copy retain, overwrite release, scope release) must follow the
  // active tag/element tree; POD and handle types answer without recursion (handles are
  // managed directly). Struct dtors are invisible here: ownership of a struct's fields
  // lives in hir::HirUnit::destructors, and the caller decides whether the dtor or the
  // field walk owns cleanup.
  [[nodiscard]] bool needs_lifecycle(TypeId id) const;

  // S02.3.R07: strict, lossless widening only; `null` converts to any pointer.
  [[nodiscard]] bool implicitly_convertible(TypeId from, TypeId to) const;

  // The value-range join of two numeric types (R2): the type that can represent every
  // value of both. Returns an invalid TypeId when neither direction is safe
  // (e.g. `int` ↔ `uint`, `long` ↔ `ulong`).
  [[nodiscard]] TypeId common_numeric_type(TypeId a, TypeId b) const;

  // Explicit `as` conversions: any numeric↔numeric (including narrowing and
  // int↔float), pointer↔pointer, pointer↔integer, and null→pointer.
  [[nodiscard]] bool explicitly_convertible(TypeId from, TypeId to) const;

  // Whether `value` fits an integer type's range (value is the literal's non-negative magnitude).
  [[nodiscard]] bool integer_fits(TypeId id, std::uint64_t value) const;
  // Whether a signed mathematical value fits an integer scalar type's range.
  [[nodiscard]] bool integer_value_fits(TypeId id, std::int64_t value) const;

 private:
  [[nodiscard]] bool needs_lifecycle(TypeId id, std::vector<std::uint32_t>& visiting) const;

  // References to TypeInfo must stay valid while later declarations grow the table:
  // builders cache `types_.info(...)` across expression/body construction, and a vector
  // would reallocate underneath them. `std::deque` never invalidates references on
  // push_back.
  mutable std::deque<TypeInfo> types_;
  mutable std::unordered_map<std::uint32_t, TypeId> pointer_types_;
  mutable std::unordered_map<std::uint32_t, TypeId> dynamic_array_types_;
  mutable std::unordered_map<std::uint32_t, TypeId> elements_types_;
  mutable std::unordered_map<std::uint64_t, TypeId> array_types_;
  mutable std::unordered_map<std::string, TypeId> callable_types_;
  mutable std::unordered_map<std::string, TypeId> named_types_;
  mutable std::unordered_map<std::uint32_t, TypeId> dynamic_types_;
  mutable std::unordered_map<std::uint32_t, TypeId> weak_types_;
  mutable std::unordered_map<std::uint32_t, TypeId> const_types_;
  std::uint32_t pointer_bits_ = 64;
  std::uint32_t pointer_align_ = 8;
  bool char_signed_ = true;
  TypeId index_exception_{};
  TypeId key_exception_{};
  TypeId null_reference_exception_{};
  TypeId type_cast_exception_{};
  TypeId borrow_conflict_exception_{};
  TypeId weak_exception_{};
  TypeId invalid_operation_exception_{};
  TypeId arithmetic_exception_{};
  TypeId out_of_memory_exception_{};
  TypeId thread_start_exception_{};
  TypeId stack_overflow_exception_{};
  TypeId self_type_{};
  TypeId type_info_{};
  TypeId exception_interface_{};
};

}  // namespace muc
