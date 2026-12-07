// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the MIR verifier
// not:       see mir/mir_verify.hpp
// pass:      mir
// concept:   MIR verification

#include "mir/mir_verify.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace muc {
namespace {

class Verifier {
 public:
  Verifier(const mir::MirUnit& unit, const TypeTable& types,
           const std::unordered_set<std::uint32_t>* dtor_types, MirVerifyOptions options)
      : unit_(unit), types_(types), dtor_types_(dtor_types), options_(options) {}

  std::optional<std::string> run() {
    for (std::size_t i = 0; i < unit_.functions.size(); ++i) {
      verify_function(unit_.functions[i], i);
      if (!error_.empty()) return error_;
    }
    return std::nullopt;
  }

 private:
  bool fail(std::string message) {
    if (error_.empty()) error_ = std::move(message);
    return false;
  }

  [[nodiscard]] std::optional<TypeId> local_type(const mir::MirFunction& function,
                                                 MirLocalId id) const {
    if (!id.valid() || id.value() >= function.locals.size()) return std::nullopt;
    return function.locals[id.value()].type;
  }

  // Whether destroying a value of `type` must run user destructors somewhere inside it
  // (static arrays and variant payloads included). The type table cannot see user
  // destructors, so the lowering supplies the set of types that declare one.
  [[nodiscard]] bool contains_user_destructor(TypeId type) const {
    if (dtor_types_ == nullptr || !types_.valid(type)) return false;
    switch (types_.kind(type)) {
      case TypeKind::Struct: {
        if (dtor_types_->contains(type.value())) return true;
        for (const StructField& field : types_.info(type).fields) {
          if (contains_user_destructor(field.type)) return true;
        }
        return false;
      }
      case TypeKind::Array: return contains_user_destructor(types_.info(type).element);
      case TypeKind::Variant: {
        for (const VariantAlt& alternative : types_.info(type).alternatives) {
          for (TypeId payload : alternative.payload) {
            if (contains_user_destructor(payload)) return true;
          }
        }
        return false;
      }
      default: return false;
    }
  }

  [[nodiscard]] bool release_needed(TypeId type) const {
    return types_.needs_lifecycle(type) || contains_user_destructor(type);
  }

  [[nodiscard]] std::optional<TypeId> place_type(const mir::MirFunction& function,
                                                 const mir::Place& place, const char* where) {
    std::optional<TypeId> type = local_type(function, place.local);
    if (!type) {
      fail(std::string(where) + ": place local out of range");
      return std::nullopt;
    }
    for (const mir::Projection& projection : place.projections) {
      if (projection.kind == mir::Projection::Kind::Index) {
        if (!types_.valid(*type) || types_.kind(*type) != TypeKind::Array) {
          fail(std::string(where) + ": index projection on a non-array");
          return std::nullopt;
        }
        const std::optional<TypeId> index_type = local_type(function, projection.index);
        if (!index_type || *index_type != types_.isize_type()) {
          fail(std::string(where) + ": index local is not isize");
          return std::nullopt;
        }
        type = types_.info(*type).element;
      } else if (projection.kind == mir::Projection::Kind::VariantTag) {
        if (!types_.valid(*type) || types_.kind(*type) != TypeKind::Variant) {
          fail(std::string(where) + ": variant tag projection on a non-variant");
          return std::nullopt;
        }
        type = types_.int_type();
      } else if (projection.kind == mir::Projection::Kind::VariantPayload) {
        if (!types_.valid(*type) || types_.kind(*type) != TypeKind::Variant) {
          fail(std::string(where) + ": variant payload projection on a non-variant");
          return std::nullopt;
        }
        const TypeInfo& info = types_.info(*type);
        if (projection.field >= info.alternatives.size() ||
            projection.payload_index >= info.alternatives[projection.field].payload.size()) {
          fail(std::string(where) + ": variant payload index out of range");
          return std::nullopt;
        }
        type = info.alternatives[projection.field].payload[projection.payload_index];
      } else if (projection.kind == mir::Projection::Kind::DynamicIndex) {
        if (!types_.valid(*type) || !types_.is_dynamic_array(*type)) {
          fail(std::string(where) + ": dynamic index on a non-dynamic array");
          return std::nullopt;
        }
        const std::optional<TypeId> index_type = local_type(function, projection.index);
        if (!index_type || *index_type != types_.isize_type()) {
          fail(std::string(where) + ": dynamic index local is not isize");
          return std::nullopt;
        }
        type = types_.info(*type).element;
      } else if (projection.kind == mir::Projection::Kind::Deref ||
                 projection.kind == mir::Projection::Kind::PtrIndex) {
        if (types_.valid(*type) && types_.is_class(*type)) {
          // Dereferencing a class handle yields the same class object type.
          continue;
        }
        if (!types_.valid(*type) || !types_.is_pointer(*type)) {
          fail(std::string(where) + ": deref projection on a non-pointer");
          return std::nullopt;
        }
        if (projection.kind == mir::Projection::Kind::PtrIndex) {
          const std::optional<TypeId> index_type = local_type(function, projection.index);
          if (!index_type || *index_type != types_.isize_type()) {
            fail(std::string(where) + ": pointer index local is not isize");
            return std::nullopt;
          }
        }
        type = types_.info(*type).element;
      } else {
        const bool is_aggregate =
            types_.valid(*type) &&
            (types_.kind(*type) == TypeKind::Struct ||
             types_.kind(*type) == TypeKind::Union ||
             types_.kind(*type) == TypeKind::Class);
        if (!is_aggregate) {
          fail(std::string(where) + ": field projection on a non-aggregate");
          return std::nullopt;
        }
        const TypeInfo& info = types_.info(*type);
        if (projection.field >= info.fields.size()) {
          fail(std::string(where) + ": field index out of range");
          return std::nullopt;
        }
        type = info.fields[projection.field].type;
      }
    }
    return type;
  }

  bool check_operand(const mir::MirFunction& function, const mir::Operand& operand,
                     const char* where, bool allow_void = false) {
    if (!types_.valid(operand.type)) return fail(std::string(where) + ": invalid operand type");
    return std::visit(
        [&](const auto& value) -> bool {
          using T = std::decay_t<decltype(value)>;
          if constexpr (std::is_same_v<T, mir::Place>) {
            const auto type = place_type(function, value, where);
            if (!type) return false;
            if (!types_.const_compatible(*type, operand.type) &&
                !(types_.is_weak(operand.type) && types_.is_class(*type) &&
                  types_.info(operand.type).element == *type)) {
              return fail(std::string(where) + ": operand type does not match its place");
            }
            return true;
          } else if constexpr (std::is_same_v<T, mir::IntConstant>) {
            if (!types_.is_integer(operand.type) && !types_.is_enum(operand.type)) {
              return fail(std::string(where) + ": int constant with a non-integer type");
            }
            return true;
          } else if constexpr (std::is_same_v<T, mir::FloatConstant>) {
            if (!types_.is_float(operand.type)) {
              return fail(std::string(where) + ": float constant with a non-float type");
            }
            return true;
          } else if constexpr (std::is_same_v<T, mir::BoolConstant>) {
            if (!types_.is_bool(operand.type)) {
              return fail(std::string(where) + ": bool constant with a non-bool type");
            }
            return true;
          } else if constexpr (std::is_same_v<T, mir::CharConstant>) {
            if (operand.type != types_.char_type()) {
              return fail(std::string(where) + ": char constant with a non-char type");
            }
            return true;
          } else if constexpr (std::is_same_v<T, mir::CStringConstant>) {
            if (!types_.is_pointer(operand.type) ||
                types_.unqualified(types_.info(operand.type).element) !=
                    types_.char_type()) {
              return fail(std::string(where) + ": C string constant with a non-char* type");
            }
            return true;
          } else if constexpr (std::is_same_v<T, mir::NullConstant>) {
            if (!types_.is_null(operand.type) && !types_.is_pointer(operand.type) &&
                !types_.is_function_pointer(operand.type) &&
                !types_.is_delegate(operand.type) && !types_.is_class(operand.type) &&
                !types_.is_interface_value(operand.type) &&
                !types_.is_weak(operand.type)) {
              return fail(std::string(where) + ": null constant with a non-pointer type");
            }
            return true;
          } else {
            if (!allow_void || !types_.is_void(operand.type)) {
              return fail(std::string(where) + ": void value used as an operand");
            }
            return true;
          }
        },
        operand.value);
  }

  bool rvalue_type(const mir::MirFunction& function, const mir::Rvalue& rvalue, TypeId* out,
                   const char* where) {
    return std::visit(
        [&](const auto& value) -> bool {
          using T = std::decay_t<decltype(value)>;
          if constexpr (std::is_same_v<T, mir::Operand>) {
            if (!check_operand(function, value, where)) return false;
            *out = value.type;
            return true;
          } else if constexpr (std::is_same_v<T, mir::UnaryRvalue>) {
            if (!check_operand(function, value.operand, where)) return false;
            const TypeId operand = value.operand.type;
            if (value.op == UnaryOp::LogicalNot) {
              if (!types_.is_bool(operand)) return fail(std::string(where) + ": 'not' needs a bool");
              *out = operand;
              return true;
            }
            if (value.op == UnaryOp::BitNot) {
              if (!types_.is_integer(operand)) {
                return fail(std::string(where) + ": '~' needs an integer");
              }
              *out = operand;
              return true;
            }
            if (!types_.is_numeric(operand)) {
              return fail(std::string(where) + ": unary arithmetic needs a number");
            }
            *out = operand;
            return true;
          } else if constexpr (std::is_same_v<T, mir::BinaryRvalue>) {
            if (!check_operand(function, value.lhs, where)) return false;
            if (!check_operand(function, value.rhs, where)) return false;
            const TypeId lhs = value.lhs.type;
            const TypeId rhs = value.rhs.type;
            switch (value.op) {
              case BinaryOp::LogicalAnd:
              case BinaryOp::LogicalOr:
                if (!types_.is_bool(lhs) || !types_.is_bool(rhs)) {
                  return fail(std::string(where) + ": logical operator needs bool operands");
                }
                *out = types_.bool_type();
                return true;
              case BinaryOp::Less:
              case BinaryOp::LessEqual:
              case BinaryOp::Greater:
              case BinaryOp::GreaterEqual:
              case BinaryOp::Equal:
              case BinaryOp::NotEqual:
                if (lhs != rhs) {
                  return fail(std::string(where) + ": comparison operands have different types");
                }
                *out = types_.bool_type();
                return true;
              default: break;
            }
            if ((value.op == BinaryOp::Add || value.op == BinaryOp::Subtract) &&
                types_.is_pointer(lhs) && types_.is_integer(rhs)) {
              *out = lhs;
              return true;
            }
            if (value.op == BinaryOp::Add && types_.is_integer(lhs) && types_.is_pointer(rhs)) {
              *out = rhs;
              return true;
            }
            if (value.op == BinaryOp::Subtract && types_.is_pointer(lhs) &&
                types_.is_pointer(rhs)) {
              if (lhs != rhs) {
                return fail(std::string(where) + ": binary operands have different types");
              }
              *out = types_.isize_type();
              return true;
            }
            if (lhs != rhs) {
              return fail(std::string(where) + ": binary operands have different types");
            }
            const bool bitwise = value.op == BinaryOp::BitOr || value.op == BinaryOp::BitXor ||
                                 value.op == BinaryOp::BitAnd ||
                                 value.op == BinaryOp::ShiftLeft ||
                                 value.op == BinaryOp::ShiftRight;
            if (bitwise ? !types_.is_integer(lhs) : !types_.is_numeric(lhs)) {
              return fail(std::string(where) + ": binary operand type is not allowed");
            }
            *out = lhs;
            return true;
          } else if constexpr (std::is_same_v<T, mir::AddressRvalue>) {
            const auto type = place_type(function, value.place, where);
            if (!type) return false;
            *out = types_.pointer_to(*type);
            return true;
          } else if constexpr (std::is_same_v<T, mir::FunctionAddressRvalue>) {
            if (!value.function.valid() ||
                value.function.value() >= unit_.functions.size()) {
              return fail(std::string(where) + ": function out of range");
            }
            if (!types_.is_function_pointer(value.type)) {
              return fail(std::string(where) + ": invalid function pointer type");
            }
            *out = value.type;
            return true;
          } else if constexpr (std::is_same_v<T, mir::GlobalAddressRvalue>) {
            if (!types_.is_pointer(value.type) ||
                types_.info(value.type).element != value.base_type) {
              return fail(std::string(where) + ": invalid global address type");
            }
            *out = value.type;
            return true;
          } else if constexpr (std::is_same_v<T, mir::ExternGlobalRvalue>) {
            if (!types_.valid(value.type) || types_.is_void(value.type)) {
              return fail(std::string(where) + ": invalid extern type");
            }
            *out = value.type;
            return true;
          } else if constexpr (std::is_same_v<T, mir::ZeroRvalue>) {
            if (!types_.valid(value.type) || types_.is_void(value.type)) {
              return fail(std::string(where) + ": invalid zero type");
            }
            *out = value.type;
            return true;
          } else {
            if (!check_operand(function, value.operand, where)) return false;
            if (!types_.valid(value.to)) return fail(std::string(where) + ": invalid cast target");
            const bool allowed =
                value.explicit_cast
                    ? types_.explicitly_convertible(value.operand.type, value.to)
                    : types_.implicitly_convertible(value.operand.type, value.to);
            if (!allowed) return fail(std::string(where) + ": conversion is not allowed");
            *out = value.to;
            return true;
          }
        },
        rvalue);
  }

  void verify_function(const mir::MirFunction& function, std::size_t index) {
    if (function.id != FuncId{static_cast<std::uint32_t>(index)}) {
      fail("function " + std::to_string(index) + ": id does not match its index");
      return;
    }
    if (!types_.valid(function.return_type)) {
      fail("function " + std::to_string(index) + ": invalid return type");
      return;
    }
    for (std::size_t i = 0; i < function.locals.size(); ++i) {
      const mir::MirLocal& local = function.locals[i];
      if (!types_.valid(local.type)) {
        fail("function " + std::to_string(index) + ": local " + std::to_string(i) +
             " has an invalid type");
        return;
      }
      if (types_.is_void(local.type)) {
        fail("function " + std::to_string(index) + ": local " + std::to_string(i) +
             " has type void");
        return;
      }
    }
    std::vector<bool> is_param(function.locals.size(), false);
    for (MirLocalId param : function.params) {
      if (!param.valid() || param.value() >= function.locals.size()) {
        fail("function " + std::to_string(index) + ": parameter id out of range");
        return;
      }
      if (is_param[param.value()]) {
        fail("function " + std::to_string(index) + ": duplicate parameter");
        return;
      }
      is_param[param.value()] = true;
      if (!function.locals[param.value()].is_param) {
        fail("function " + std::to_string(index) + ": parameter local is not marked");
        return;
      }
    }
    // Locals flagged as parameters (including hidden capture bindings) start initialized.
    for (std::size_t i = 0; i < function.locals.size(); ++i) {
      if (function.locals[i].is_param) is_param[i] = true;
    }

    if (!function.entry.valid()) {
      if (!function.blocks.empty()) {
        fail("function " + std::to_string(index) + ": declaration has blocks");
      }
      return;
    }
    if (function.blocks.empty() || function.entry.value() >= function.blocks.size()) {
      fail("function " + std::to_string(index) + ": invalid entry block");
      return;
    }

    for (std::size_t b = 0; b < function.blocks.size(); ++b) {
      const mir::BasicBlock& block = function.blocks[b];
      if (block.id != BlockId{static_cast<std::uint32_t>(b)}) {
        fail("function " + std::to_string(index) + ": block id does not match its index");
        return;
      }
      if (!block.span.valid()) {
        fail("function " + std::to_string(index) + ": block " + std::to_string(b) +
             " has no source span");
        return;
      }
      if (!block.terminator) {
        fail("function " + std::to_string(index) + ": block " + std::to_string(b) +
             " has no terminator");
        return;
      }
      verify_block(function, index, block);
      if (!error_.empty()) return;
    }
    verify_initialization(function, index, is_param);
    if (!error_.empty()) return;

    verify_check_order(function, index);
    if (!error_.empty()) return;
    verify_borrow_guards(function, index);
  }

  // A runtime check that must execute before a guarded access in the same basic block.
  struct CheckKey {
    enum class Kind : std::uint8_t { Bounds, Null };
    Kind kind = Kind::Bounds;
    std::uint32_t root = 0;
    std::string path;
    std::uint32_t index = 0;
    bool operator<(const CheckKey& other) const {
      return std::tie(kind, root, path, index) <
             std::tie(other.kind, other.root, other.path, other.index);
    }
    bool operator==(const CheckKey& other) const {
      return std::tie(kind, root, path, index) ==
             std::tie(other.kind, other.root, other.path, other.index);
    }
  };

  struct PointerOrigin {
    std::uint32_t root = 0;
    std::uint64_t offset = 0;
    std::uint64_t capacity = 0;
    bool offset_known = false;
    bool capacity_known = false;
    bool operator==(const PointerOrigin&) const = default;
  };

  struct CheckState {
    std::set<CheckKey> available;
    // Dynamic-length temp -> the array place it was read from.
    std::map<std::uint32_t, std::pair<std::uint32_t, std::string>> dynamic_lengths;
    // Integer locals assigned from a constant in this block (literal indices are in-range by
    // construction when the array length is static).
    std::map<std::uint32_t, std::uint64_t> constants;
    // Pointer-typed locals whose address origin is known (address-of/copy/cast chains).
    std::map<std::uint32_t, PointerOrigin> origins;
    // Pointer-typed locals that are definitely null (null literal or cast of one).
    std::set<std::uint32_t> null_pointers;
  };

  static void append_projection_key(std::string& path, const mir::Projection& projection) {
    path += static_cast<char>('a' + static_cast<int>(projection.kind));
    path += ',';
    path += std::to_string(projection.field);
    path += ',';
    path += std::to_string(projection.payload_index);
    path += ',';
    path += std::to_string(projection.index.valid() ? projection.index.value() : ~0u);
    path += ';';
  }

  [[nodiscard]] static std::string place_path(const mir::Place& place) {
    std::string path;
    for (const mir::Projection& projection : place.projections) {
      append_projection_key(path, projection);
    }
    return path;
  }

  [[nodiscard]] static std::optional<MirLocalId> simple_place_local(
      const mir::Operand& operand) {
    const auto* place = std::get_if<mir::Place>(&operand.value);
    if (place == nullptr || !place->projections.empty()) return std::nullopt;
    return place->local;
  }

  // Best-effort projection type; a nullopt here means the type pass reports the error.
  [[nodiscard]] std::optional<TypeId> lenient_place_type(const mir::MirFunction& function,
                                                         const mir::Place& place) const {
    const std::optional<TypeId> start = local_type(function, place.local);
    if (!start.has_value()) return std::nullopt;
    TypeId type = *start;
    for (const mir::Projection& projection : place.projections) {
      if (!types_.valid(type)) return std::nullopt;
      switch (projection.kind) {
        case mir::Projection::Kind::Index:
          if (types_.kind(type) != TypeKind::Array) return std::nullopt;
          type = types_.info(type).element;
          break;
        case mir::Projection::Kind::DynamicIndex:
          if (types_.kind(type) != TypeKind::DynamicArray) return std::nullopt;
          type = types_.info(type).element;
          break;
        case mir::Projection::Kind::Deref:
        case mir::Projection::Kind::PtrIndex:
          if (types_.is_class(type)) break;
          if (!types_.is_pointer(type)) return std::nullopt;
          type = types_.info(type).element;
          break;
        case mir::Projection::Kind::Field: {
          const TypeKind kind = types_.kind(type);
          if ((kind != TypeKind::Struct && kind != TypeKind::Union &&
               kind != TypeKind::Class) ||
              projection.field >= types_.info(type).fields.size()) {
            return std::nullopt;
          }
          type = types_.info(type).fields[projection.field].type;
          break;
        }
        case mir::Projection::Kind::VariantTag: type = types_.int_type(); break;
        case mir::Projection::Kind::VariantPayload: {
          if (types_.kind(type) != TypeKind::Variant) return std::nullopt;
          const TypeInfo& info = types_.info(type);
          if (projection.field >= info.alternatives.size() ||
              projection.payload_index >=
                  info.alternatives[projection.field].payload.size()) {
            return std::nullopt;
          }
          type = info.alternatives[projection.field].payload[projection.payload_index];
          break;
        }
      }
    }
    return type;
  }

  // Requires a prior check for every indexed projection and every class-handle dereference
  // in `place`. Unchecked statements (unsafe blocks/functions) are exempt. A static-array
  // index that is a non-negative constant below the length is safe by construction.
  bool require_place_checks(const mir::MirFunction& function, const mir::Place& place,
                            bool unsafe, const CheckState& state) {
    mir::Place prefix{place.local, {}};
    for (const mir::Projection& projection : place.projections) {
      if (projection.kind == mir::Projection::Kind::Index ||
          projection.kind == mir::Projection::Kind::DynamicIndex) {
        if (!unsafe && options_.bounds_checks) {
          bool statically_safe = false;
          if (projection.kind == mir::Projection::Kind::Index) {
            const std::optional<TypeId> array_type =
                lenient_place_type(function, prefix);
            const auto found = state.constants.find(projection.index.value());
            if (array_type.has_value() && types_.kind(*array_type) == TypeKind::Array &&
                found != state.constants.end()) {
              const std::int64_t value = static_cast<std::int64_t>(found->second);
              statically_safe = value >= 0 &&
                                static_cast<std::uint64_t>(value) <
                                    types_.info(*array_type).length;
            }
          }
          if (!statically_safe) {
            const CheckKey key{CheckKey::Kind::Bounds, prefix.local.value(),
                               place_path(prefix),
                               projection.index.valid() ? projection.index.value() : 0};
            if (!state.available.contains(key)) {
              return fail("indexed access without a preceding bounds check");
            }
          }
        }
      } else if (projection.kind == mir::Projection::Kind::Deref ||
                 projection.kind == mir::Projection::Kind::PtrIndex) {
        const std::optional<TypeId> type = lenient_place_type(function, prefix);
        const bool class_deref = projection.kind == mir::Projection::Kind::Deref &&
                                 type.has_value() && types_.is_class(*type);
        if (class_deref) {
          if (!unsafe && options_.null_checks) {
            const bool receiver_only =
                prefix.projections.empty() && prefix.local.valid() &&
                prefix.local.value() < function.locals.size() &&
                function.locals[prefix.local.value()].is_receiver;
            if (!receiver_only) {
              const CheckKey key{CheckKey::Kind::Null, prefix.local.value(),
                                 place_path(prefix), ~0u};
              if (!state.available.contains(key)) {
                return fail("class dereference without a preceding null check");
              }
            }
          }
        } else if (!unsafe) {
          // A raw pointer dereference (including `p[i]`) is an unsafe operation. `ref`
          // parameters, method receivers, and compiler-managed pointers are safe by
          // contract; everything else needs an explicit unsafe statement.
          const bool safe_root =
              prefix.projections.empty() && prefix.local.valid() &&
              prefix.local.value() < function.locals.size() &&
              (function.locals[prefix.local.value()].is_ref ||
               function.locals[prefix.local.value()].is_receiver ||
               function.locals[prefix.local.value()].is_trusted);
          if (projection.kind == mir::Projection::Kind::PtrIndex || !safe_root) {
            return fail("pointer dereference outside an unsafe context");
          }
        }
      }
      prefix.projections.push_back(projection);
    }
    return true;
  }

  template <class Fn>
  static void for_each_rvalue_place(const mir::Rvalue& rvalue, Fn&& fn) {
    const auto operand = [&](const mir::Operand& value) {
      if (const auto* place = std::get_if<mir::Place>(&value.value)) fn(*place);
    };
    std::visit(
        [&](const auto& data) {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, mir::Operand>) {
            operand(data);
          } else if constexpr (std::is_same_v<T, mir::UnaryRvalue>) {
            operand(data.operand);
          } else if constexpr (std::is_same_v<T, mir::BinaryRvalue>) {
            operand(data.lhs);
            operand(data.rhs);
          } else if constexpr (std::is_same_v<T, mir::CastRvalue>) {
            operand(data.operand);
          } else if constexpr (std::is_same_v<T, mir::AddressRvalue>) {
            fn(data.place);
          }
        },
        rvalue);
  }

  template <class Fn>
  static void for_each_stmt_place(const mir::Stmt& statement, Fn&& fn) {
    const auto operand = [&](const mir::Operand& value) {
      if (const auto* place = std::get_if<mir::Place>(&value.value)) fn(*place);
    };
    std::visit(
        [&](const auto& data) {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, mir::AssignStmt>) {
            fn(data.place);
            for_each_rvalue_place(data.rvalue, fn);
          } else if constexpr (std::is_same_v<T, mir::ClearStmt>) {
            fn(data.place);
          } else if constexpr (std::is_same_v<T, mir::CallStmt>) {
            for (const mir::Operand& arg : data.args) operand(arg);
            if (data.has_destination) fn(data.destination);
          } else if constexpr (std::is_same_v<T, mir::CheckBoundsStmt>) {
            operand(data.index);
            if (data.has_dynamic_length) operand(data.length_operand);
          } else if constexpr (std::is_same_v<T, mir::CheckNullStmt>) {
            operand(data.pointer);
          } else if constexpr (std::is_same_v<T, mir::CheckArithmeticStmt>) {
            operand(data.lhs);
            operand(data.rhs);
          } else if constexpr (std::is_same_v<T, mir::CheckFloatToIntStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::WeakUpgradeStmt>) {
            operand(data.weak);
          } else if constexpr (std::is_same_v<T, mir::BorrowAcquireStmt> ||
                               std::is_same_v<T, mir::BorrowReleaseStmt> ||
                               std::is_same_v<T, mir::BorrowCheckStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::TagCheckStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::FreeObjectStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::MakeDynamicStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::DynamicCallStmt>) {
            for (const mir::Operand& arg : data.args) operand(arg);
          } else if constexpr (std::is_same_v<T, mir::ExternStoreStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::DelegateIsNullStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::DelegateEqualsStmt>) {
            operand(data.left);
            operand(data.right);
          } else if constexpr (std::is_same_v<T, mir::DynamicLengthStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::NewArrayStmt>) {
            operand(data.length);
          } else if constexpr (std::is_same_v<T, mir::ArrayElementAddressStmt>) {
            operand(data.array);
            operand(data.index);
          } else if constexpr (std::is_same_v<T, mir::MakeCapturingDelegateStmt>) {
            for (const mir::Operand& capture : data.captures) operand(capture);
          } else if constexpr (std::is_same_v<T, mir::MakeDelegateStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::IndirectCallStmt>) {
            operand(data.callee);
            for (const mir::Operand& arg : data.args) operand(arg);
          } else if constexpr (std::is_same_v<T, mir::RetainStmt> ||
                               std::is_same_v<T, mir::ReleaseStmt>) {
            operand(data.value);
          } else if constexpr (std::is_same_v<T, mir::ThrowStmt>) {
            if (!data.rethrow) operand(data.value);
          }
        },
        statement.data);
  }

  void kill_check_keys(std::uint32_t root, CheckState& state) {
    for (auto it = state.available.begin(); it != state.available.end();) {
      const bool bounds_index = it->kind == CheckKey::Kind::Bounds && it->index == root;
      if (it->root == root || bounds_index) {
        it = state.available.erase(it);
      } else {
        ++it;
      }
    }
    state.dynamic_lengths.erase(root);
    for (auto it = state.dynamic_lengths.begin(); it != state.dynamic_lengths.end();) {
      if (it->second.first == root) {
        it = state.dynamic_lengths.erase(it);
      } else {
        ++it;
      }
    }
    state.constants.erase(root);
    state.origins.erase(root);
    state.null_pointers.erase(root);
  }

  void kill_invalidated(const mir::Stmt& statement, CheckState& state) {
    const auto kill = [&](MirLocalId id) {
      if (id.valid()) kill_check_keys(id.value(), state);
    };
    std::visit(
        [&](const auto& data) {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, mir::AssignStmt>) {
            kill(data.place.local);
            if (const auto* address = std::get_if<mir::AddressRvalue>(&data.rvalue)) {
              kill(address->place.local);
            }
          } else if constexpr (std::is_same_v<T, mir::ClearStmt>) {
            kill(data.place.local);
          } else if constexpr (std::is_same_v<T, mir::CallStmt>) {
            if (data.has_destination) kill(data.destination.local);
          } else if constexpr (std::is_same_v<T, mir::DynamicCallStmt> ||
                               std::is_same_v<T, mir::IndirectCallStmt>) {
            if (data.has_destination) kill(data.destination);
          } else if constexpr (std::is_same_v<T, mir::WeakUpgradeStmt> ||
                               std::is_same_v<T, mir::BorrowAcquireStmt> ||
                               std::is_same_v<T, mir::AllocateStmt> ||
                               std::is_same_v<T, mir::MakeDynamicStmt> ||
                               std::is_same_v<T, mir::ExceptionPendingStmt> ||
                               std::is_same_v<T, mir::CatchMatchStmt> ||
                               std::is_same_v<T, mir::CatchBindStmt> ||
                               std::is_same_v<T, mir::DynamicUpcastStmt> ||
                               std::is_same_v<T, mir::DynamicIsStmt> ||
                               std::is_same_v<T, mir::DynamicCastStmt> ||
                               std::is_same_v<T, mir::NewArrayStmt> ||
                               std::is_same_v<T, mir::ArrayElementAddressStmt> ||
                               std::is_same_v<T, mir::MakeCapturingDelegateStmt> ||
                               std::is_same_v<T, mir::MakeDelegateStmt> ||
                               std::is_same_v<T, mir::DynamicLengthStmt>) {
            kill(data.destination);
            if constexpr (std::is_same_v<T, mir::CatchBindStmt>) {
              kill(data.value_destination);
              kill(data.tag_destination);
            }
          } else if constexpr (std::is_same_v<T, mir::ExceptionStateStmt>) {
            kill(data.value);
            kill(data.tag);
          }
        },
        statement.data);
  }

  using KeySet = std::set<CheckKey>;
  using EdgeKey = std::pair<std::size_t, std::size_t>;

  static std::optional<CheckKey> bounds_key(const mir::CheckBoundsStmt& check) {
    const std::optional<MirLocalId> index = simple_place_local(check.index);
    if (!index.has_value() || !check.array.local.valid()) return std::nullopt;
    return CheckKey{CheckKey::Kind::Bounds, check.array.local.value(),
                    place_path(check.array), index->value()};
  }

  static std::optional<CheckKey> null_key(const mir::CheckNullStmt& check) {
    const auto* place = std::get_if<mir::Place>(&check.pointer.value);
    if (place == nullptr) return std::nullopt;
    return CheckKey{CheckKey::Kind::Null, place->local.value(), place_path(*place), ~0u};
  }

  template <class Fn>
  static void for_each_fail_block(const mir::Stmt& statement, Fn&& fn) {
    std::visit(
        [&](const auto& data) {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, mir::CheckBoundsStmt> ||
                        std::is_same_v<T, mir::CheckNullStmt> ||
                        std::is_same_v<T, mir::CheckArithmeticStmt> ||
                        std::is_same_v<T, mir::CheckFloatToIntStmt> ||
                        std::is_same_v<T, mir::TagCheckStmt> ||
                        std::is_same_v<T, mir::BorrowCheckStmt> ||
                        std::is_same_v<T, mir::DynamicCastStmt>) {
            fn(data.fail);
          } else if constexpr (std::is_same_v<T, mir::WeakUpgradeStmt>) {
            if (data.throwing) fn(data.fail);
          } else if constexpr (std::is_same_v<T, mir::NewArrayStmt>) {
            fn(data.arithmetic_fail);
            fn(data.oom_fail);
          }
        },
        statement.data);
  }

  // A direct integer assignment, a cast of one, or a bare copy of a known-constant local.
  static void apply_constant_assignment(const mir::Stmt& statement, CheckState& state) {
    const auto* assign = std::get_if<mir::AssignStmt>(&statement.data);
    if (assign == nullptr || !assign->place.projections.empty() ||
        !assign->place.local.valid()) {
      return;
    }
    const std::uint32_t local = assign->place.local.value();
    const auto from_operand = [&](const mir::Operand& operand) {
      if (const auto* constant = std::get_if<mir::IntConstant>(&operand.value)) {
        state.constants[local] = constant->value;
        return;
      }
      if (const auto* place = std::get_if<mir::Place>(&operand.value);
          place != nullptr && place->projections.empty()) {
        const auto found = state.constants.find(place->local.value());
        if (found != state.constants.end()) {
          state.constants[local] = found->second;
        }
      }
    };
    if (const auto* operand = std::get_if<mir::Operand>(&assign->rvalue)) {
      from_operand(*operand);
    } else if (const auto* cast = std::get_if<mir::CastRvalue>(&assign->rvalue)) {
      from_operand(cast->operand);
    }
  }

  [[nodiscard]] std::uint64_t type_bytes(TypeId type) const {
    if (!types_.valid(type)) return 0;
    const TypeInfo& info = types_.info(type);
    return info.bits == 0 ? 0 : (info.bits + 7) / 8;
  }

  // The address origin of `&place`: the root local, the byte offset, and how many bytes from
  // that address remain inside the addressed place. Dynamic indices and pointer dereferences
  // make the origin unknown (nullopt); they are not needed for the ref/mem checks today.
  [[nodiscard]] std::optional<PointerOrigin> pointer_origin_for_place(
      const mir::MirFunction& function, const mir::Place& place,
      const CheckState& state) const {
    const std::optional<TypeId> start = local_type(function, place.local);
    if (!start.has_value() || !types_.valid(*start)) return std::nullopt;
    TypeId type = *start;
    const TypeKind root_kind = types_.kind(type);
    if (root_kind == TypeKind::Class || root_kind == TypeKind::Interface ||
        root_kind == TypeKind::DynamicInterface || root_kind == TypeKind::Delegate ||
        root_kind == TypeKind::Weak || root_kind == TypeKind::DynamicArray) {
      return std::nullopt;
    }
    PointerOrigin origin;
    origin.root = place.local.value();
    origin.offset = 0;
    origin.offset_known = true;
    origin.capacity = type_bytes(type);
    origin.capacity_known = origin.capacity > 0;
    for (const mir::Projection& projection : place.projections) {
      switch (projection.kind) {
        case mir::Projection::Kind::Field: {
          const TypeKind kind = types_.kind(type);
          if (kind == TypeKind::Class || kind == TypeKind::Interface ||
              kind == TypeKind::DynamicInterface ||
              projection.field >= types_.info(type).fields.size()) {
            return std::nullopt;
          }
          if (kind != TypeKind::Struct && kind != TypeKind::Union) return std::nullopt;
          const StructField& field = types_.info(type).fields[projection.field];
          origin.offset += field.offset;
          type = field.type;
          origin.capacity = type_bytes(type);
          origin.capacity_known = origin.capacity > 0;
          break;
        }
        case mir::Projection::Kind::Index: {
          if (types_.kind(type) != TypeKind::Array) return std::nullopt;
          const TypeId element = types_.info(type).element;
          const std::uint64_t element_bytes = type_bytes(element);
          const auto constant = state.constants.find(projection.index.value());
          if (constant == state.constants.end() || element_bytes == 0) {
            origin.offset_known = false;
            origin.capacity_known = false;
            type = element;
            break;
          }
          const std::int64_t index = static_cast<std::int64_t>(constant->second);
          const std::uint64_t length = types_.info(type).length;
          if (index < 0 || static_cast<std::uint64_t>(index) >= length) return std::nullopt;
          origin.offset += static_cast<std::uint64_t>(index) * element_bytes;
          origin.capacity = (length - static_cast<std::uint64_t>(index)) * element_bytes;
          origin.capacity_known = origin.capacity > 0;
          type = element;
          break;
        }
        case mir::Projection::Kind::VariantTag:
          type = types_.int_type();
          origin.capacity = type_bytes(type);
          origin.capacity_known = origin.capacity > 0;
          break;
        case mir::Projection::Kind::VariantPayload: {
          if (types_.kind(type) != TypeKind::Variant) return std::nullopt;
          const TypeInfo& info = types_.info(type);
          if (projection.field >= info.alternatives.size() ||
              projection.payload_index >=
                  info.alternatives[projection.field].payload.size()) {
            return std::nullopt;
          }
          origin.offset += info.payload_offset;
          type = info.alternatives[projection.field].payload[projection.payload_index];
          origin.capacity = type_bytes(type);
          origin.capacity_known = origin.capacity > 0;
          break;
        }
        case mir::Projection::Kind::DynamicIndex:
        case mir::Projection::Kind::Deref:
        case mir::Projection::Kind::PtrIndex:
          return std::nullopt;
      }
    }
    return origin;
  }

  void apply_pointer_origin(const mir::MirFunction& function, const mir::Stmt& statement,
                            CheckState& state) {
    const auto* assign = std::get_if<mir::AssignStmt>(&statement.data);
    if (assign == nullptr || !assign->place.projections.empty() ||
        !assign->place.local.valid()) {
      return;
    }
    const std::optional<TypeId> target = local_type(function, assign->place.local);
    if (!target.has_value() || !types_.valid(*target) ||
        (!types_.is_pointer(*target) && !types_.is_function_pointer(*target))) {
      return;
    }
    std::optional<PointerOrigin> origin;
    std::optional<bool> known_null;
    const auto null_from = [&](const mir::Operand& operand) -> std::optional<bool> {
      if (std::holds_alternative<mir::NullConstant>(operand.value)) return true;
      if (const auto* place = std::get_if<mir::Place>(&operand.value);
          place != nullptr && place->projections.empty() &&
          state.null_pointers.contains(place->local.value())) {
        return true;
      }
      return std::nullopt;
    };
    if (const auto* address = std::get_if<mir::AddressRvalue>(&assign->rvalue)) {
      origin = pointer_origin_for_place(function, address->place, state);
    } else if (const auto* operand = std::get_if<mir::Operand>(&assign->rvalue)) {
      known_null = null_from(*operand);
      if (const auto* place = std::get_if<mir::Place>(&operand->value);
          place != nullptr && place->projections.empty()) {
        const auto found = state.origins.find(place->local.value());
        if (found != state.origins.end()) origin = found->second;
      }
    } else if (const auto* cast = std::get_if<mir::CastRvalue>(&assign->rvalue)) {
      known_null = null_from(cast->operand);
      if (const auto* place = std::get_if<mir::Place>(&cast->operand.value);
          place != nullptr && place->projections.empty()) {
        const auto found = state.origins.find(place->local.value());
        if (found != state.origins.end()) origin = found->second;
      }
    }
    if (origin.has_value()) {
      state.origins[assign->place.local.value()] = *origin;
    } else {
      state.origins.erase(assign->place.local.value());
    }
    if (known_null.value_or(false)) {
      state.null_pointers.insert(assign->place.local.value());
    } else {
      state.null_pointers.erase(assign->place.local.value());
    }
  }

  [[nodiscard]] std::optional<std::uint64_t> constant_value(
      const CheckState& state, const mir::Operand& operand) const {
    if (const auto* constant = std::get_if<mir::IntConstant>(&operand.value)) {
      return constant->value;
    }
    if (const auto* place = std::get_if<mir::Place>(&operand.value);
        place != nullptr && place->projections.empty()) {
      const auto found = state.constants.find(place->local.value());
      if (found != state.constants.end()) return found->second;
    }
    return std::nullopt;
  }

  [[nodiscard]] static std::optional<std::uint32_t> pointer_local(
      const mir::Operand& operand) {
    const auto* place = std::get_if<mir::Place>(&operand.value);
    if (place == nullptr || !place->projections.empty() || !place->local.valid()) {
      return std::nullopt;
    }
    return place->local.value();
  }

  [[nodiscard]] std::optional<std::uint32_t> origin_alignment(
      const mir::MirFunction& function, const PointerOrigin& origin) const {
    if (!origin.offset_known) return std::nullopt;
    const std::optional<TypeId> type = local_type(function, MirLocalId{origin.root});
    if (!type.has_value() || !types_.valid(*type)) return std::nullopt;
    const std::uint64_t alignment =
        std::gcd<std::uint64_t>(types_.info(*type).align, origin.offset);
    return static_cast<std::uint32_t>(alignment);
  }

  // Byte-range rules for the recognized C memory operations: destination/source capacity for
  // constant lengths, memcpy overlap, and null pointers. These are memory-safety errors even
  // in unsafe code, so the unsafe flag does not exempt them.
  bool check_mem_intrinsic(const mir::CallStmt& call, const CheckState& state) {
    if (call.mem == mir::MemIntrinsic::None) return true;
    if (!call.callee.valid() || call.callee.value() >= unit_.functions.size()) {
      return fail("mem intrinsic: callee out of range");
    }
    const mir::MirFunction& callee = unit_.functions[call.callee.value()];
    if (!callee.is_extern || call.args.size() != 3) {
      return fail("mem intrinsic: expected an extern call with three arguments");
    }
    const auto pointer = [&](const mir::Operand& arg) {
      return types_.is_pointer(arg.type) || types_.is_null(arg.type);
    };
    const auto integer = [&](const mir::Operand& arg) {
      return types_.is_integer(arg.type) || types_.is_enum(arg.type);
    };
    const bool fill = call.mem == mir::MemIntrinsic::Fill;
    if (!pointer(call.args[0]) ||
        (fill ? !integer(call.args[1]) : !pointer(call.args[1])) ||
        !integer(call.args[2])) {
      return fail("mem intrinsic: argument types do not match the operation");
    }
    const std::optional<std::uint64_t> length = constant_value(state, call.args[2]);
    const bool non_zero_length = !length.has_value() || *length != 0;
    const auto null_argument = [&](std::size_t index) {
      if (std::holds_alternative<mir::NullConstant>(call.args[index].value)) return true;
      const std::optional<std::uint32_t> local = pointer_local(call.args[index]);
      return local.has_value() && state.null_pointers.contains(*local);
    };
    if (non_zero_length && (null_argument(0) || (!fill && null_argument(1)))) {
      return fail("mem intrinsic: null pointer with a nonzero or unknown length");
    }

    const auto origin = [&](std::size_t index) -> std::optional<PointerOrigin> {
      const std::optional<std::uint32_t> local = pointer_local(call.args[index]);
      if (!local.has_value()) return std::nullopt;
      const auto found = state.origins.find(*local);
      if (found == state.origins.end()) return std::nullopt;
      return found->second;
    };
    const auto check_capacity = [&](std::size_t index, const char* what) {
      if (!length.has_value()) return true;
      const std::optional<PointerOrigin> known = origin(index);
      if (!known.has_value() || !known->capacity_known) return true;
      if (*length > known->capacity) {
        return fail(std::string("mem intrinsic: ") + what +
                    " length exceeds the object's size");
      }
      return true;
    };
    if (!check_capacity(0, "destination")) return false;
    if (!fill && !check_capacity(1, "source")) return false;

    if (call.mem == mir::MemIntrinsic::Copy && length.has_value() && *length > 0) {
      const std::optional<std::uint32_t> destination_local = pointer_local(call.args[0]);
      const std::optional<std::uint32_t> source_local = pointer_local(call.args[1]);
      if (destination_local.has_value() && source_local.has_value() &&
          *destination_local == *source_local) {
        return fail("mem intrinsic: memcpy source and destination are the same address");
      }
      const std::optional<PointerOrigin> destination = origin(0);
      const std::optional<PointerOrigin> source = origin(1);
      if (destination.has_value() && source.has_value() &&
          destination->offset_known && source->offset_known &&
          destination->root == source->root) {
        const std::uint64_t destination_begin = destination->offset;
        const std::uint64_t destination_end = destination_begin + *length;
        const std::uint64_t source_begin = source->offset;
        const std::uint64_t source_end = source_begin + *length;
        if (destination_begin < source_end && source_begin < destination_end) {
          return fail("mem intrinsic: memcpy source and destination overlap");
        }
      }
    }
    return true;
  }

  // Ref arguments must bind a naturally aligned place: the callee may read or write through
  // the reference without an unsafe block. Unsafe call sites take responsibility.
  bool check_ref_alignment(const mir::MirFunction& function, const mir::CallStmt& call,
                           bool unsafe, const CheckState& state) {
    if (unsafe || call.args.empty()) return true;
    if (!call.callee.valid() || call.callee.value() >= unit_.functions.size()) return true;
    const mir::MirFunction& callee = unit_.functions[call.callee.value()];
    const std::size_t count = std::min(call.args.size(), callee.params.size());
    for (std::size_t i = 0; i < count; ++i) {
      const MirLocalId param = callee.params[i];
      if (!param.valid() || param.value() >= callee.locals.size()) continue;
      if (!callee.locals[param.value()].is_ref) continue;
      const std::optional<std::uint32_t> local = pointer_local(call.args[i]);
      if (!local.has_value()) continue;
      const auto found = state.origins.find(*local);
      if (found == state.origins.end()) continue;
      const TypeId parameter_type = callee.locals[param.value()].type;
      if (!types_.valid(parameter_type) || !types_.is_pointer(parameter_type)) continue;
      const TypeId referred = types_.unqualified(types_.info(parameter_type).element);
      if (!types_.valid(referred)) continue;
      const std::uint32_t required = types_.info(referred).align;
      const std::optional<std::uint32_t> actual =
          origin_alignment(function, found->second);
      if (actual.has_value() && *actual < required) {
        return fail("ref argument is not aligned for its type");
      }
    }
    return true;
  }

  // The availability state after one statement: killed keys, then the keys it establishes.
  CheckState simulate_out(const mir::MirFunction& function, const mir::Stmt& statement,
                          CheckState state) {
    kill_invalidated(statement, state);
    apply_constant_assignment(statement, state);
    apply_pointer_origin(function, statement, state);
    if (const auto* check = std::get_if<mir::CheckBoundsStmt>(&statement.data)) {
      if (const auto key = bounds_key(*check)) state.available.insert(*key);
    } else if (const auto* check = std::get_if<mir::CheckNullStmt>(&statement.data)) {
      if (const auto key = null_key(*check)) state.available.insert(*key);
    }
    return state;
  }

  static bool same_flow_state(const CheckState& left, const CheckState& right) {
    return left.available == right.available && left.constants == right.constants &&
           left.origins == right.origins && left.null_pointers == right.null_pointers;
  }

  static CheckState join_flow_states(const CheckState& left, const CheckState& right) {
    CheckState joined;
    std::set_intersection(left.available.begin(), left.available.end(),
                          right.available.begin(), right.available.end(),
                          std::inserter(joined.available, joined.available.begin()));
    for (const auto& constant : left.constants) {
      const auto found = right.constants.find(constant.first);
      if (found != right.constants.end() && found->second == constant.second) {
        joined.constants.insert(constant);
      }
    }
    for (const auto& origin : left.origins) {
      const auto found = right.origins.find(origin.first);
      if (found != right.origins.end() && found->second == origin.second) {
        joined.origins.insert(origin);
      }
    }
    std::set_intersection(left.null_pointers.begin(), left.null_pointers.end(),
                          right.null_pointers.begin(), right.null_pointers.end(),
                          std::inserter(joined.null_pointers,
                                        joined.null_pointers.begin()));
    return joined;
  }

  // Cross-block must analysis: a bounds/null check is available at a use only when every
  // path from the entry establishes it and no write to the guarded root or index kills it.
  // Fail edges carry the state at the failing check. A block without predecessors (dead
  // code) starts from the universal set, so it can never authorize a use by itself.
  void verify_check_order(const mir::MirFunction& function, std::size_t function_index) {
    const std::size_t blocks = function.blocks.size();
    KeySet universe;
    for (const mir::BasicBlock& block : function.blocks) {
      for (const mir::Stmt& statement : block.stmts) {
        if (const auto* check = std::get_if<mir::CheckBoundsStmt>(&statement.data)) {
          if (const auto key = bounds_key(*check)) universe.insert(*key);
        } else if (const auto* check = std::get_if<mir::CheckNullStmt>(&statement.data)) {
          if (const auto key = null_key(*check)) universe.insert(*key);
        }
      }
    }

    std::vector<std::vector<std::pair<std::size_t, std::optional<std::size_t>>>> predecessors(
        blocks);
    for (std::size_t b = 0; b < blocks; ++b) {
      const mir::BasicBlock& block = function.blocks[b];
      for (std::size_t i = 0; i < block.stmts.size(); ++i) {
        for_each_fail_block(block.stmts[i], [&](BlockId fail) {
          if (fail.valid() && fail.value() < blocks) {
            predecessors[fail.value()].push_back({b, i});
          }
        });
      }
      if (!block.terminator) continue;
      std::visit(
          [&](const auto& terminator) {
            using T = std::decay_t<decltype(terminator)>;
            if constexpr (std::is_same_v<T, mir::GotoTerminator>) {
              if (terminator.target.valid() && terminator.target.value() < blocks) {
                predecessors[terminator.target.value()].push_back({b, std::nullopt});
              }
            } else if constexpr (std::is_same_v<T, mir::BranchTerminator>) {
              for (BlockId target : {terminator.then_block, terminator.else_block}) {
                if (target.valid() && target.value() < blocks) {
                  predecessors[target.value()].push_back({b, std::nullopt});
                }
              }
            }
          },
          *block.terminator);
    }

    CheckState top_state;
    top_state.available = universe;
    std::vector<CheckState> in_sets(blocks, top_state);
    std::vector<CheckState> out_sets(blocks, top_state);
    std::map<EdgeKey, CheckState> edge_states;
    for (std::size_t b = 0; b < blocks; ++b) {
      for (std::size_t i = 0; i < function.blocks[b].stmts.size(); ++i) {
        edge_states[{b, i}] = top_state;
      }
    }
    if (function.entry.valid() && function.entry.value() < blocks) {
      in_sets[function.entry.value()] = CheckState{};
    }

    bool changed = true;
    std::size_t iterations = 0;
    while (changed) {
      changed = false;
      for (std::size_t b = 0; b < blocks; ++b) {
        CheckState state = in_sets[b];
        const mir::BasicBlock& block = function.blocks[b];
        for (std::size_t i = 0; i < block.stmts.size(); ++i) {
          for_each_fail_block(block.stmts[i], [&](BlockId) {
            if (!same_flow_state(edge_states[{b, i}], state)) {
              edge_states[{b, i}] = state;
              changed = true;
            }
          });
          state = simulate_out(function, block.stmts[i], std::move(state));
        }
        if (!same_flow_state(out_sets[b], state)) {
          out_sets[b] = std::move(state);
          changed = true;
        }
      }
      for (std::size_t b = 0; b < blocks; ++b) {
        CheckState next = top_state;
        if (function.entry.valid() && function.entry.value() == b) {
          next = CheckState{};
        } else {
          bool first = true;
          for (const auto& predecessor : predecessors[b]) {
            const CheckState& source =
                predecessor.second.has_value()
                    ? edge_states[{predecessor.first, *predecessor.second}]
                    : out_sets[predecessor.first];
            if (first) {
              next = source;
              first = false;
            } else {
              next = join_flow_states(next, source);
            }
          }
        }
        if (!same_flow_state(in_sets[b], next)) {
          in_sets[b] = std::move(next);
          changed = true;
        }
      }
      if (++iterations > blocks * 2 + 8) {
        fail("function " + std::to_string(function_index) +
             ": check availability analysis did not converge");
        return;
      }
    }

    for (std::size_t b = 0; b < blocks; ++b) {
      verify_block_check_order(function, function_index, b, in_sets[b]);
      if (!error_.empty()) return;
    }
  }

  // Per-block verification with the computed entry state. Constants and dynamic-length
  // definitions are block-local: lowering materializes them immediately before their check.
  void verify_block_check_order(const mir::MirFunction& function, std::size_t function_index,
                                std::size_t block_index, const CheckState& in_state) {
    CheckState state = in_state;
    state.dynamic_lengths.clear();
    const mir::BasicBlock& block = function.blocks[block_index];
    for (const mir::Stmt& statement : block.stmts) {
      for_each_stmt_place(statement, [&](const mir::Place& place) {
        if (error_.empty()) {
          require_place_checks(function, place, statement.unsafe, state);
        }
      });
      if (!error_.empty()) {
        error_ = "function " + std::to_string(function_index) + ", block " +
                 std::to_string(block_index) + ": " + error_;
        return;
      }

      kill_invalidated(statement, state);
      apply_constant_assignment(statement, state);
      apply_pointer_origin(function, statement, state);

      if (const auto* call = std::get_if<mir::CallStmt>(&statement.data)) {
        if (!check_mem_intrinsic(*call, state)) return;
        if (!check_ref_alignment(function, *call, statement.unsafe, state)) return;
      }

      if (const auto* check = std::get_if<mir::CheckBoundsStmt>(&statement.data)) {
        if (!statement.unsafe &&
            !require_place_checks(function, check->array, statement.unsafe, state)) {
          return;
        }
        const std::optional<TypeId> array_type = lenient_place_type(function, check->array);
        if (!array_type.has_value()) continue;
        if (!check->has_dynamic_length) {
          if (types_.kind(*array_type) != TypeKind::Array) {
            fail("bounds check: static length on a non-static array");
            continue;
          }
          if (check->length != types_.info(*array_type).length) {
            fail("bounds check: length does not match the guarded array");
            continue;
          }
        } else {
          if (types_.kind(*array_type) != TypeKind::DynamicArray) {
            fail("bounds check: dynamic length on a non-dynamic array");
            continue;
          }
          const std::optional<MirLocalId> length_local =
              simple_place_local(check->length_operand);
          if (!length_local.has_value()) {
            fail("bounds check: dynamic length is not a local");
            continue;
          }
          const auto found = state.dynamic_lengths.find(length_local->value());
          if (found == state.dynamic_lengths.end() ||
              found->second.first != check->array.local.value() ||
              found->second.second != place_path(check->array)) {
            fail("bounds check: dynamic length is not the guarded array's own length");
            continue;
          }
        }
        if (const auto key = bounds_key(*check)) state.available.insert(*key);
      } else if (const auto* check = std::get_if<mir::CheckNullStmt>(&statement.data)) {
        if (const auto key = null_key(*check)) state.available.insert(*key);
      } else if (const auto* length = std::get_if<mir::DynamicLengthStmt>(&statement.data)) {
        if (length->destination.valid()) {
          if (const auto* place = std::get_if<mir::Place>(&length->value.value)) {
            state.dynamic_lengths[length->destination.value()] = {
                place->local.value(), place_path(*place)};
          } else {
            state.dynamic_lengths.erase(length->destination.value());
          }
        }
      }
    }
    if (!error_.empty()) {
      error_ = "function " + std::to_string(function_index) + ", block " +
               std::to_string(block_index) + ": " + error_;
      return;
    }

    if (block.terminator.has_value()) {
      std::visit(
          [&](const auto& terminator) {
            using T = std::decay_t<decltype(terminator)>;
            bool unsafe = false;
            if constexpr (std::is_same_v<T, mir::BranchTerminator> ||
                          std::is_same_v<T, mir::ReturnTerminator>) {
              unsafe = terminator.unsafe;
            }
            const auto check_operand = [&](const mir::Operand& operand) {
              if (const auto* place = std::get_if<mir::Place>(&operand.value)) {
                require_place_checks(function, *place, unsafe, state);
              }
            };
            if constexpr (std::is_same_v<T, mir::BranchTerminator>) {
              check_operand(terminator.condition);
            } else if constexpr (std::is_same_v<T, mir::ReturnTerminator>) {
              if (terminator.has_value) check_operand(terminator.value);
            }
          },
          *block.terminator);
      if (!error_.empty()) {
        error_ = "function " + std::to_string(function_index) + ", block " +
                 std::to_string(block_index) + ": " + error_;
      }
    }
  }



  bool check_policy(mir::CheckPolicy policy, bool unsafe, const char* where) {
    switch (policy) {
      case mir::CheckPolicy::AlwaysCheck:
      case mir::CheckPolicy::DebugOnly:
      case mir::CheckPolicy::ReleaseElidable:
        return true;
      case mir::CheckPolicy::UnsafeNoCheck:
        if (!unsafe) {
          return fail(std::string(where) +
                      ": UnsafeNoCheck outside an unsafe statement");
        }
        return true;
    }
    return fail(std::string(where) + ": invalid check policy");
  }

  bool check_fail_block(const mir::MirFunction& function, BlockId fail_block, TypeId expected,
                        const char* where) {
    if (!fail_block.valid() || fail_block.value() >= function.blocks.size()) {
      return fail(std::string(where) + ": fail block out of range");
    }
    const mir::BasicBlock& block = function.blocks[fail_block.value()];
    if (block.stmts.empty()) {
      return fail(std::string(where) + ": fail block does not raise the expected error");
    }
    const auto* raised = std::get_if<mir::RaiseExceptionStmt>(&block.stmts.front().data);
    if (raised == nullptr || raised->tag != expected) {
      return fail(std::string(where) + ": fail block does not raise the expected error");
    }
    return true;
  }

  void verify_block(const mir::MirFunction& function, std::size_t function_index,
                    const mir::BasicBlock& block) {
    for (const mir::Stmt& statement : block.stmts) {
      if (!statement.span.valid()) {
        fail("function " + std::to_string(function_index) + ": statement has no source span");
        return;
      }
      std::visit(
          [&](const auto& data) {
            using T = std::decay_t<decltype(data)>;
            if constexpr (std::is_same_v<T, mir::AssignStmt>) {
              const auto destination = place_type(function, data.place, "assign");
              if (!destination) return;
              TypeId value = types_.error_type();
              if (!rvalue_type(function, data.rvalue, &value, "assign")) return;
              if (!types_.implicitly_convertible(value, *destination)) {
                fail("assign: rvalue type '" + std::string(types_.name(value)) +
                     "' does not match destination '" + std::string(types_.name(*destination)) +
                     "'");
                return;
              }
              for (std::size_t i = 0; i < data.place.projections.size(); ++i) {
                if (data.place.projections[i].kind != mir::Projection::Kind::VariantTag) {
                  continue;
                }
                const mir::Place prefix{
                    data.place.local,
                    std::vector<mir::Projection>(data.place.projections.begin(),
                                                 data.place.projections.begin() + i)};
                const auto variant = place_type(function, prefix, "assign tag");
                if (!variant) return;
                if (!types_.is_variant(*variant)) break;
                const auto* operand = std::get_if<mir::Operand>(&data.rvalue);
                if (operand == nullptr) break;
                const auto* constant = std::get_if<mir::IntConstant>(&operand->value);
                if (constant != nullptr &&
                    constant->value >= types_.info(*variant).alternatives.size()) {
                  fail("assign: variant tag out of range");
                }
                break;
              }
            } else if constexpr (std::is_same_v<T, mir::ClearStmt>) {
              const auto type = place_type(function, data.place, "clear");
              if (!type) return;
              if (data.type != *type) {
                fail("clear: type '" + std::string(types_.name(data.type)) +
                     "' does not match place type '" + std::string(types_.name(*type)) + "'");
              }
              if (!release_needed(*type)) {
                fail("clear: place is not a managed handle");
              }
            } else if constexpr (std::is_same_v<T, mir::CallStmt>) {
              if (!data.callee.valid() || data.callee.value() >= unit_.functions.size()) {
                fail("call: callee index out of range");
                return;
              }
              const mir::MirFunction& callee = unit_.functions[data.callee.value()];
              if ((!callee.is_variadic && data.args.size() != callee.params.size()) ||
                  (callee.is_variadic && data.args.size() < callee.params.size())) {
                fail("call: argument count mismatch");
                return;
              }
              for (std::size_t i = 0; i < data.args.size(); ++i) {
                if (!check_operand(function, data.args[i], "call argument")) return;
                if (i >= callee.params.size()) continue;  // varargs are unchecked
                const MirLocalId param_id = callee.params[i];
                if (!param_id.valid() || param_id.value() >= callee.locals.size()) {
                  fail("call: callee parameter id out of range");
                  return;
                }
                const TypeId param = callee.locals[param_id.value()].type;
                if (!types_.valid(param)) {
                  fail("call: callee parameter has invalid type");
                  return;
                }
                if (!types_.implicitly_convertible(data.args[i].type, param)) {
                  fail("call: argument type mismatch");
                  return;
                }
              }
              const bool returns_void = types_.is_void(callee.return_type);
              if (returns_void == data.has_destination) {
                fail("call: destination presence does not match the return type");
                return;
              }
              if (data.has_destination) {
                const auto destination = place_type(function, data.destination, "call destination");
                if (!destination) return;
                if (*destination != callee.return_type) {
                  fail("call: destination type is not the return type");
                }
              }
            } else if constexpr (std::is_same_v<T, mir::CheckBoundsStmt>) {
              if (!check_operand(function, data.index, "bounds check")) return;
              if (data.has_dynamic_length) {
                if (!check_operand(function, data.length_operand, "bounds length")) return;
                if (data.length_operand.type != types_.isize_type()) {
                  fail("bounds check: dynamic length is not isize");
                }
              }
              if (data.index.type != types_.isize_type()) {
                fail("bounds check: index is not isize");
                return;
              }
              if (data.length == 0 && !data.has_dynamic_length) {
                fail("bounds check: zero length");
              }
              check_fail_block(function, data.fail, types_.index_error_type(),
                               "bounds check");
              check_policy(data.policy, statement.unsafe, "bounds check");
            } else if constexpr (std::is_same_v<T, mir::WeakUpgradeStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("weak upgrade: destination out of range");
                return;
              }
              if (!check_operand(function, data.weak, "weak upgrade")) return;
              const TypeId destination_type =
                  function.locals[data.destination.value()].type;
              const bool weak_source =
                  types_.is_weak(data.weak.type) &&
                  destination_type == types_.info(data.weak.type).element;
              const bool strong_source =
                  types_.is_class(data.weak.type) && destination_type == data.weak.type;
              if (!weak_source && !strong_source) {
                fail("weak upgrade: expected a weak value of the result type");
              }
              if (data.throwing) {
                check_fail_block(function, data.fail, types_.weak_error_type(),
                                 "weak upgrade");
                check_policy(data.policy, statement.unsafe, "weak upgrade");
              }
            } else if constexpr (std::is_same_v<T, mir::TagCheckStmt>) {
              if (!check_operand(function, data.value, "tag check")) return;
              const TypeId variant_type = types_.unqualified(data.value.type);
              if (!types_.is_variant(variant_type)) {
                fail("tag check: operand is not a variant");
              } else if (data.alternative >=
                         types_.info(variant_type).alternatives.size()) {
                fail("tag check: alternative out of range");
              }
              check_fail_block(function, data.fail, types_.borrow_conflict_error_type(),
                               "tag check");
              check_policy(data.policy, statement.unsafe, "tag check");
            } else if constexpr (std::is_same_v<T, mir::BorrowAcquireStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("borrow acquire: destination out of range");
                return;
              }
              if (!check_operand(function, data.value, "borrow acquire")) return;
              if (!function.locals[data.destination.value()].is_borrow_guard) {
                fail("borrow acquire: destination is not a borrow guard");
              }
              if (function.locals[data.destination.value()].type != data.value.type) {
                fail("borrow acquire: destination type mismatch");
              }
              if (!types_.is_class(data.value.type) &&
                  !types_.is_dynamic_array(data.value.type)) {
                fail("borrow acquire: operand is not reference storage");
              }
            } else if constexpr (std::is_same_v<T, mir::BorrowReleaseStmt>) {
              if (!check_operand(function, data.value, "borrow release")) return;
              const auto* guard = std::get_if<mir::Place>(&data.value.value);
              if (guard == nullptr || !guard->projections.empty() ||
                  !guard->local.valid() ||
                  guard->local.value() >= function.locals.size() ||
                  !function.locals[guard->local.value()].is_borrow_guard) {
                fail("borrow release: operand is not a whole borrow guard");
              }
              if (!types_.is_class(data.value.type) &&
                  !types_.is_dynamic_array(data.value.type)) {
                fail("borrow release: operand is not reference storage");
              }
            } else if constexpr (std::is_same_v<T, mir::BorrowCheckStmt>) {
              if (!check_operand(function, data.value, "borrow check")) return;
              if (!types_.is_class(data.value.type) &&
                  !types_.is_dynamic_array(data.value.type)) {
                fail("borrow check: operand is not reference storage");
              }
              check_fail_block(function, data.fail, types_.borrow_conflict_error_type(),
                               "borrow check");
              check_policy(data.policy, statement.unsafe, "borrow check");
            } else if constexpr (std::is_same_v<T, mir::CheckNullStmt>) {
              if (!check_operand(function, data.pointer, "null check")) return;
              if (!types_.is_pointer(data.pointer.type) &&
                  !types_.is_class(data.pointer.type) &&
                  !types_.is_function_pointer(data.pointer.type) &&
                  !types_.is_delegate(data.pointer.type) &&
                  !types_.is_interface_value(data.pointer.type)) {
                fail("null check: operand is not a pointer or class handle");
              }
              check_fail_block(function, data.fail, types_.null_reference_error_type(),
                               "null check");
              check_policy(data.policy, statement.unsafe, "null check");

            } else if constexpr (std::is_same_v<T, mir::CheckArithmeticStmt>) {
              if (!check_operand(function, data.lhs, "arithmetic check") ||
                  !check_operand(function, data.rhs, "arithmetic check")) {
                return;
              }
              if (!types_.is_integer(data.lhs.type) ||
                  !types_.is_integer(data.rhs.type)) {
                fail("arithmetic check: operands are not integers");
                return;
              }
              check_fail_block(function, data.fail, types_.arithmetic_error_type(),
                               "arithmetic check");
              check_policy(data.policy, statement.unsafe, "arithmetic check");

            } else if constexpr (std::is_same_v<T, mir::CheckFloatToIntStmt>) {
              if (!check_operand(function, data.value, "float-to-int check")) return;
              if (!types_.is_float(data.value.type)) {
                fail("float-to-int check: operand is not a float");
                return;
              }
              if (!types_.is_integer(data.to)) {
                fail("float-to-int check: destination is not an integer");
                return;
              }
              check_fail_block(function, data.fail, types_.arithmetic_error_type(),
                               "float-to-int check");
              check_policy(data.policy, statement.unsafe, "float-to-int check");

            } else if constexpr (std::is_same_v<T, mir::DynamicUpcastStmt>) {
              if (!data.receiver.valid() ||
                  data.receiver.value() >= function.locals.size() ||
                  !types_.is_interface_value(types_.unqualified(
                      function.locals[data.receiver.value()].type))) {
                fail("dynamic upcast: invalid receiver");
                return;
              }
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size() ||
                  !types_.is_interface_value(types_.unqualified(
                      function.locals[data.destination.value()].type))) {
                fail("dynamic upcast: invalid destination");
              }
              if (!types_.valid(data.target_interface) ||
                  !types_.is_interface(types_.unqualified(data.target_interface))) {
                fail("dynamic upcast: target is not a valid interface");
              }
            } else if constexpr (std::is_same_v<T, mir::DynamicIsStmt>) {
              if (!data.receiver.valid() ||
                  data.receiver.value() >= function.locals.size()) {
                fail("dynamic is: receiver out of range");
                return;
              }
              if (!types_.is_interface_value(
                      function.locals[data.receiver.value()].type)) {
                fail("dynamic is: receiver is not a dynamic interface");
              }
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size() ||
                  function.locals[data.destination.value()].type != types_.bool_type()) {
                fail("dynamic is: destination is not bool");
              }
              if (!types_.is_class(data.concrete)) {
                if (!types_.is_class(data.concrete) &&
                    !types_.is_interface(data.concrete)) {
                  fail("dynamic is: target is not a class or interface");
                }
              }
            } else if constexpr (std::is_same_v<T, mir::DynamicCastStmt>) {
              if (!data.receiver.valid() ||
                  data.receiver.value() >= function.locals.size()) {
                fail("dynamic cast: receiver out of range");
                return;
              }
              if (!types_.is_interface_value(
                      function.locals[data.receiver.value()].type)) {
                fail("dynamic cast: receiver is not a dynamic interface");
              }
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("dynamic cast: destination out of range");
                return;
              }
              {
                const TypeId destination_type =
                    function.locals[data.destination.value()].type;
                const bool class_cast = destination_type == data.concrete;
                const bool interface_cast =
                    types_.is_dynamic_interface(destination_type) &&
                    types_.info(destination_type).element == data.concrete;
                if (!class_cast && !interface_cast) {
                  fail("dynamic cast: destination type mismatch");
                }
              }
              check_fail_block(function, data.fail, types_.type_cast_error_type(),
                               "dynamic cast");
              check_policy(data.policy, statement.unsafe, "dynamic cast");
            } else if constexpr (std::is_same_v<T, mir::RaiseExceptionStmt>) {
              if (!types_.is_class(data.tag)) {
                fail("raise: tag is not a class");
              }
            } else if constexpr (std::is_same_v<T, mir::FreeObjectStmt>) {
              if (!check_operand(function, data.value, "free object")) return;
              if (!types_.is_class(data.value.type)) {
                fail("free object: operand is not a class handle");
              }
            } else if constexpr (std::is_same_v<T, mir::AllocateStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("allocate: destination out of range");
                return;
              }
              const TypeId type = function.locals[data.destination.value()].type;
              if (!types_.is_class(type)) {
                fail("allocate: destination is not a class handle");
                return;
              }
              if (data.bytes < (types_.info(type).object_bits + 7) / 8) {
                fail("allocate: size is smaller than the object layout");
              }
            } else if constexpr (std::is_same_v<T, mir::MakeDynamicStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("make-dynamic: destination out of range");
                return;
              }
              const TypeId type =
                  types_.unqualified(function.locals[data.destination.value()].type);
              const TypeId interface_type = types_.unqualified(data.interface_type);
              const bool matching_interface =
                  type == interface_type ||
                  (types_.is_dynamic_interface(type) &&
                   types_.info(type).element == interface_type);
              if (!types_.is_interface_value(type) ||
                  !types_.is_interface(interface_type) || !matching_interface) {
                fail("make-dynamic: destination is not the matching interface");
                return;
              }
              if (!check_operand(function, data.value, "make-dynamic value")) return;
              if (!types_.is_class(data.value.type) && !types_.is_struct(data.value.type)) {
                fail("make-dynamic: value is not a class or struct");
                return;
              }
              if (!types_.is_class(data.concrete)) {
                fail("make-dynamic: concrete type is not a class");
                return;
              }
            } else if constexpr (std::is_same_v<T, mir::DynamicIsStmt>) {
              if (!data.receiver.valid() ||
                  data.receiver.value() >= function.locals.size()) {
                fail("dynamic is: receiver out of range");
                return;
              }
              if (!types_.is_interface_value(
                      function.locals[data.receiver.value()].type)) {
                fail("dynamic is: receiver is not a dynamic interface");
              }
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size() ||
                  function.locals[data.destination.value()].type != types_.bool_type()) {
                fail("dynamic is: destination is not bool");
              }
              if (!types_.is_class(data.concrete) &&
                  !types_.is_interface(data.concrete)) {
                fail("dynamic is: target is not a class or interface");
              }
            } else if constexpr (std::is_same_v<T, mir::DynamicCastStmt>) {
              if (!data.receiver.valid() ||
                  data.receiver.value() >= function.locals.size()) {
                fail("dynamic cast: receiver out of range");
                return;
              }
              if (!types_.is_interface_value(
                      function.locals[data.receiver.value()].type)) {
                fail("dynamic cast: receiver is not a dynamic interface");
              }
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("dynamic cast: destination out of range");
                return;
              }
              {
                const TypeId destination_type =
                    function.locals[data.destination.value()].type;
                const bool class_cast = destination_type == data.concrete;
                const bool interface_cast =
                    types_.is_dynamic_interface(destination_type) &&
                    types_.info(destination_type).element == data.concrete;
                if (!class_cast && !interface_cast) {
                  fail("dynamic cast: destination type mismatch");
                }
              }
              check_fail_block(function, data.fail, types_.type_cast_error_type(),
                               "dynamic cast");
              check_policy(data.policy, statement.unsafe, "dynamic cast");
            } else if constexpr (std::is_same_v<T, mir::DynamicCallStmt>) {
              if (!data.receiver.valid() ||
                  data.receiver.value() >= function.locals.size()) {
                fail("dynamic call: receiver out of range");
                return;
              }
              const TypeId receiver_type =
                  types_.unqualified(function.locals[data.receiver.value()].type);
              const TypeId interface_type = types_.unqualified(data.interface_type);
              const bool matching_interface =
                  receiver_type == interface_type ||
                  (types_.is_dynamic_interface(receiver_type) &&
                   types_.info(receiver_type).element == interface_type);
              if (!types_.is_interface_value(receiver_type) ||
                  !types_.is_interface(interface_type) || !matching_interface) {
                fail("dynamic call: receiver is not the matching interface");
                return;
              }
              if (data.has_destination) {
                const auto destination =
                    place_type(function, mir::Place{data.destination, {}}, "dynamic call");
                if (!destination) return;
              }
              for (const mir::Operand& arg : data.args) {
                if (!check_operand(function, arg, "dynamic call argument")) return;
              }
            } else if constexpr (std::is_same_v<T, mir::ExceptionPendingStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("exception pending: destination out of range");
                return;
              }
              if (function.locals[data.destination.value()].type != types_.bool_type()) {
                fail("exception pending: destination is not bool");
              }
            } else if constexpr (std::is_same_v<T, mir::SetExceptionPendingStmt>) {
              // no operands
            } else if constexpr (std::is_same_v<T, mir::RestoreExceptionPendingStmt>) {
              if (!data.source.valid() || data.source.value() >= function.locals.size()) {
                fail("restore exception pending: source out of range");
                return;
              }
              if (function.locals[data.source.value()].type != types_.bool_type()) {
                fail("restore exception pending: source is not bool");
              }
            } else if constexpr (std::is_same_v<T, mir::ExceptionStateStmt> ||
                                 std::is_same_v<T, mir::RestoreExceptionStateStmt>) {
              if (!data.value.valid() || data.value.value() >= function.locals.size() ||
                  !data.tag.valid() || data.tag.value() >= function.locals.size()) {
                fail("exception state: slot out of range");
                return;
              }
            } else if constexpr (std::is_same_v<T, mir::UncaughtCheckStmt>) {
              // terminal check inserted in the unwind block
            } else if constexpr (std::is_same_v<T, mir::ThrowStmt>) {
              if (!data.rethrow) {
                if (!check_operand(function, data.value, "throw value")) return;
                if (!types_.is_class(data.value.type) &&
                    !types_.is_dynamic_interface(data.value.type)) {
                  fail("throw: value is not a class handle");
                }
              } else if (data.raw_value.valid()) {
                if (data.raw_value.value() >= function.locals.size() ||
                    !types_.is_pointer(
                        function.locals[data.raw_value.value()].type)) {
                  fail("rethrow: raw value slot is not a pointer");
                }
                if (!data.tag_from_local || !data.tag_local.valid() ||
                    data.tag_local.value() >= function.locals.size() ||
                    function.locals[data.tag_local.value()].type != types_.ulong_type()) {
                  fail("rethrow: tag slot is not ulong");
                }
              }
            } else if constexpr (std::is_same_v<T, mir::CatchMatchStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("catch: destination out of range");
                return;
              }
              if (function.locals[data.destination.value()].type != types_.bool_type()) {
                fail("catch: destination is not bool");
              }
              if (!types_.is_class(data.type) && !types_.is_interface(data.type)) {
                fail("catch: type is not a class or interface");
              }
            } else if constexpr (std::is_same_v<T, mir::CatchBindStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size()) {
                fail("catch bind: destination out of range");
                return;
              }
              const TypeId destination_type = function.locals[data.destination.value()].type;
              if (data.dynamic_binding) {
                if (!types_.is_dynamic_interface(destination_type) ||
                    types_.info(destination_type).element != data.type) {
                  fail("catch bind: destination is not the matching dynamic interface");
                }
              } else if (destination_type != data.type) {
                fail("catch bind: destination type mismatch");
              }
              if (data.value_destination.valid()) {
                if (data.value_destination.value() >= function.locals.size() ||
                    !types_.is_pointer(
                        function.locals[data.value_destination.value()].type)) {
                  fail("catch bind: value slot is not a pointer");
                }
              }
              if (data.tag_destination.valid()) {
                if (data.tag_destination.value() >= function.locals.size() ||
                    function.locals[data.tag_destination.value()].type !=
                        types_.ulong_type()) {
                  fail("catch bind: tag slot is not ulong");
                }
              }
            } else if constexpr (std::is_same_v<T, mir::DelegateEqualsStmt>) {
              if (!check_operand(function, data.left, "delegate equals")) return;
              if (!check_operand(function, data.right, "delegate equals")) return;
              if (!types_.is_delegate(data.left.type) ||
                  !types_.is_delegate(data.right.type)) {
                fail("delegate equals: operands are not delegates");
              }
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size() ||
                  function.locals[data.destination.value()].type != types_.bool_type()) {
                fail("delegate equals: destination is not bool");
              }
            } else if constexpr (std::is_same_v<T, mir::DelegateIsNullStmt>) {
              if (!check_operand(function, data.value, "delegate is-null")) return;
              if (!types_.is_delegate(data.value.type)) {
                fail("delegate is-null: value is not delegate");
              }
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size() ||
                  function.locals[data.destination.value()].type != types_.bool_type()) {
                fail("delegate is-null: destination is not bool");
              }
            } else if constexpr (std::is_same_v<T, mir::DynamicLengthStmt>) {
              if (!check_operand(function, data.value, "dynamic length")) return;
              if (!types_.is_dynamic_array(data.value.type)) {
                fail("dynamic length: value is not a dynamic array");
              }
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size() ||
                  function.locals[data.destination.value()].type != types_.isize_type()) {
                fail("dynamic length: destination is not isize");
              }
            } else if constexpr (std::is_same_v<T, mir::MakeCapturingDelegateStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size() ||
                  !types_.is_delegate(
                      function.locals[data.destination.value()].type)) {
                fail("capturing delegate: destination is not delegate");
                return;
              }
              if (!types_.valid(data.env_type) || !types_.is_struct(data.env_type)) {
                fail("capturing delegate: env is not a valid struct");
                return;
              }
              const TypeInfo& env = types_.info(data.env_type);
              if (env.fields.size() != data.captures.size() + 2) {
                fail("capturing delegate: capture count mismatch");
                return;
              }
              for (std::size_t i = 0; i < data.captures.size(); ++i) {
                if (!check_operand(function, data.captures[i],
                                   "capturing delegate capture")) {
                  return;
                }
                if (data.captures[i].type != env.fields[i + 2].type) {
                  fail("capturing delegate: capture type mismatch");
                }
              }
            } else if constexpr (std::is_same_v<T, mir::NewArrayStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size() ||
                  !types_.is_dynamic_array(
                      function.locals[data.destination.value()].type)) {
                fail("new array: destination is not a dynamic array");
                return;
              }
              if (!types_.valid(data.element) || !types_.valid(data.leaf)) {
                fail("new array: invalid element or leaf type");
                return;
              }
              if (!check_operand(function, data.length, "new array length")) return;
              if (data.length.type != types_.isize_type()) {
                fail("new array: length is not isize");
              }
              const TypeId array_type =
                  function.locals[data.destination.value()].type;
              if (types_.info(array_type).element != data.element) {
                fail("new array: element does not match the array type");
              }
              std::uint64_t static_count = 1;
              TypeId walk = data.element;
              while (types_.kind(walk) == TypeKind::Array) {
                const std::uint64_t length = types_.info(walk).length;
                if (length != 0 &&
                    static_count > std::numeric_limits<std::uint64_t>::max() / length) {
                  fail("new array: static element count overflows uint64");
                  return;
                }
                static_count *= length;
                walk = types_.info(walk).element;
              }
              if (walk != data.leaf || static_count != data.static_count) {
                fail("new array: element shape does not match the leaf");
              }
              check_fail_block(function, data.arithmetic_fail,
                               types_.arithmetic_error_type(), "new array");
              check_fail_block(function, data.oom_fail,
                               types_.out_of_memory_error_type(), "new array");
            } else if constexpr (std::is_same_v<T, mir::ArrayElementAddressStmt>) {
              if (!check_operand(function, data.array, "array element address")) return;
              if (!check_operand(function, data.index, "array element index")) return;
              if (!types_.is_dynamic_array(data.array.type)) {
                fail("array element address: base is not a dynamic array");
              }
              if (data.index.type != types_.isize_type()) {
                fail("array element address: index is not isize");
              }
              if (!types_.valid(data.element)) {
                fail("array element address: invalid element type");
                return;
              }
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size() ||
                  function.locals[data.destination.value()].type !=
                      types_.pointer_to(data.element)) {
                fail("array element address: destination is not a pointer to the element");
              }
            } else if constexpr (std::is_same_v<T, mir::MakeDelegateStmt>) {
              if (!data.destination.valid() ||
                  data.destination.value() >= function.locals.size() ||
                  !types_.is_delegate(function.locals[data.destination.value()].type)) {
                fail("make-delegate: destination is not delegate");
              }
              if (!check_operand(function, data.value, "make-delegate value")) return;
              if (!types_.is_function_pointer(data.value.type)) {
                fail("make-delegate: value is not a function pointer");
              }
            } else if constexpr (std::is_same_v<T, mir::IndirectCallStmt>) {
              if (!check_operand(function, data.callee, "indirect call")) return;
              if (!types_.is_function_pointer(data.callee.type) &&
                  !types_.is_delegate(data.callee.type)) {
                fail("indirect call: callee is not callable");
                return;
              }
              const TypeInfo& signature = types_.info(data.callee.type);
              if (data.args.size() != signature.fields.size()) {
                fail("indirect call: argument count mismatch");
                return;
              }
              for (std::size_t i = 0; i < data.args.size(); ++i) {
                if (!check_operand(function, data.args[i], "indirect call argument")) return;
                if (!types_.implicitly_convertible(data.args[i].type,
                                                   signature.fields[i].type)) {
                  fail("indirect call: argument type mismatch");
                  return;
                }
              }
              const bool returns_void = types_.is_void(signature.element);
              if (returns_void == data.has_destination) {
                fail("indirect call: destination presence does not match the return type");
                return;
              }
              if (data.has_destination) {
                const auto destination = place_type(
                    function, mir::Place{data.destination, {}}, "indirect call");
                if (!destination) return;
                if (*destination != signature.element) {
                  fail("indirect call: destination type mismatch");
                }
              }
            } else if constexpr (std::is_same_v<T, mir::ExternStoreStmt>) {
              if (!check_operand(function, data.value, "extern store")) return;
              if (!types_.implicitly_convertible(data.value.type, data.type)) {
                fail("extern store: value type mismatch");
              }
            } else if constexpr (std::is_same_v<T, mir::RetainStmt> ||
                                 std::is_same_v<T, mir::ReleaseStmt>) {
              if (!check_operand(function, data.value, "reference count")) return;
              if (!release_needed(data.value.type)) {
                fail("reference count: operand is not a managed value");
              }
            }
          },
          statement.data);
      if (!error_.empty()) return;
    }

    std::visit(
        [&](const auto& terminator) {
          using T = std::decay_t<decltype(terminator)>;
          if constexpr (std::is_same_v<T, mir::GotoTerminator>) {
            if (!terminator.target.valid() || terminator.target.value() >= function.blocks.size()) {
              fail("goto: target out of range");
            }
          } else if constexpr (std::is_same_v<T, mir::BranchTerminator>) {
            if (!check_operand(function, terminator.condition, "branch condition")) return;
            if (!types_.is_bool(terminator.condition.type)) {
              fail("branch: condition is not bool");
              return;
            }
            if (!terminator.then_block.valid() ||
                terminator.then_block.value() >= function.blocks.size() ||
                !terminator.else_block.valid() ||
                terminator.else_block.value() >= function.blocks.size()) {
              fail("branch: target out of range");
            }
          } else if constexpr (std::is_same_v<T, mir::ReturnTerminator>) {
            const bool returns_void = types_.is_void(function.return_type);
            if (returns_void) {
              if (terminator.has_value) fail("return: void function returns a value");
              return;
            }
            if (!terminator.has_value) {
              fail("return: non-void function has no value");
              return;
            }
            if (!check_operand(function, terminator.value, "return value")) return;
            if (!types_.implicitly_convertible(terminator.value.type, function.return_type)) {
              fail("return: value type does not match the return type");
            }
          }
        },
        *block.terminator);
  }

  void verify_initialization(const mir::MirFunction& function, std::size_t function_index,
                             const std::vector<bool>& is_param) {
    const std::size_t locals = function.locals.size();
    const std::size_t blocks = function.blocks.size();
    std::vector<std::vector<BlockId>> predecessors(blocks);
    for (std::size_t b = 0; b < blocks; ++b) {
      const mir::BasicBlock& block = function.blocks[b];
      // Safety checks branch to their fail block from the middle of the block.
      for (const mir::Stmt& statement : block.stmts) {
        if (const auto* check = std::get_if<mir::CheckBoundsStmt>(&statement.data)) {
          if (check->fail.valid() && check->fail.value() < blocks) {
            predecessors[check->fail.value()].push_back(
                BlockId{static_cast<std::uint32_t>(b)});
          }
        } else if (const auto* cast =
                       std::get_if<mir::DynamicCastStmt>(&statement.data)) {
          if (cast->fail.valid() && cast->fail.value() < blocks) {
            predecessors[cast->fail.value()].push_back(
                BlockId{static_cast<std::uint32_t>(b)});
          }
        } else if (const auto* tag_check =
                       std::get_if<mir::TagCheckStmt>(&statement.data)) {
          if (tag_check->fail.valid() && tag_check->fail.value() < blocks) {
            predecessors[tag_check->fail.value()].push_back(
                BlockId{static_cast<std::uint32_t>(b)});
          }
        } else if (const auto* borrow =
                       std::get_if<mir::BorrowCheckStmt>(&statement.data)) {
          if (borrow->fail.valid() && borrow->fail.value() < blocks) {
            predecessors[borrow->fail.value()].push_back(
                BlockId{static_cast<std::uint32_t>(b)});
          }
        } else if (const auto* null_check =
                       std::get_if<mir::CheckNullStmt>(&statement.data)) {
          if (null_check->fail.valid() && null_check->fail.value() < blocks) {
            predecessors[null_check->fail.value()].push_back(
                BlockId{static_cast<std::uint32_t>(b)});
          }
        } else if (const auto* arithmetic_check =
                       std::get_if<mir::CheckArithmeticStmt>(&statement.data)) {
          if (arithmetic_check->fail.valid() &&
              arithmetic_check->fail.value() < blocks) {
            predecessors[arithmetic_check->fail.value()].push_back(
                BlockId{static_cast<std::uint32_t>(b)});
          }
        } else if (const auto* float_check =
                       std::get_if<mir::CheckFloatToIntStmt>(&statement.data)) {
          if (float_check->fail.valid() && float_check->fail.value() < blocks) {
            predecessors[float_check->fail.value()].push_back(
                BlockId{static_cast<std::uint32_t>(b)});
          }
        } else if (const auto* weak_upgrade =
                       std::get_if<mir::WeakUpgradeStmt>(&statement.data)) {
          if (weak_upgrade->throwing && weak_upgrade->fail.valid() &&
              weak_upgrade->fail.value() < blocks) {
            predecessors[weak_upgrade->fail.value()].push_back(
                BlockId{static_cast<std::uint32_t>(b)});
          }
        } else if (const auto* allocate =
                       std::get_if<mir::NewArrayStmt>(&statement.data)) {
          for (const BlockId fail : {allocate->arithmetic_fail, allocate->oom_fail}) {
            if (fail.valid() && fail.value() < blocks) {
              predecessors[fail.value()].push_back(
                  BlockId{static_cast<std::uint32_t>(b)});
            }
          }
        }
      }
      if (!block.terminator) continue;
      std::visit(
          [&](const auto& terminator) {
            using T = std::decay_t<decltype(terminator)>;
            if constexpr (std::is_same_v<T, mir::GotoTerminator>) {
              predecessors[terminator.target.value()].push_back(BlockId{static_cast<std::uint32_t>(b)});
            } else if constexpr (std::is_same_v<T, mir::BranchTerminator>) {
              predecessors[terminator.then_block.value()].push_back(
                  BlockId{static_cast<std::uint32_t>(b)});
              predecessors[terminator.else_block.value()].push_back(
                  BlockId{static_cast<std::uint32_t>(b)});
            }
          },
          *block.terminator);
    }

    // Must-analysis: start from the universal set (everything initialized) and intersect down.
    // Starting from false would compute the wrong (least) fixpoint at loop headers.
    std::vector<std::vector<bool>> in_sets(blocks, std::vector<bool>(locals, false));
    std::vector<std::vector<bool>> out_sets(blocks, std::vector<bool>(locals, true));
    bool changed = true;
    std::size_t iterations = 0;
    while (changed) {
      changed = false;
      for (std::size_t b = 0; b < blocks; ++b) {
        std::vector<bool> in(locals, false);
        if (function.entry.value() == b) {
          for (std::size_t i = 0; i < locals; ++i) in[i] = is_param[i];
        } else {
          // Dead blocks (no predecessors) start from the universal set: they cannot run, and
          // an all-false seed would poison must-analysis joins downstream of them.
          in.assign(locals, true);
          for (BlockId pred : predecessors[b]) {
            for (std::size_t i = 0; i < locals; ++i) {
              in[i] = in[i] && out_sets[pred.value()][i];
            }
          }
        }
        in_sets[b] = in;

        std::vector<bool> out = in;
        for (const mir::Stmt& statement : function.blocks[b].stmts) {
          std::visit(
              [&](const auto& data) {
                using T = std::decay_t<decltype(data)>;
                if constexpr (std::is_same_v<T, mir::AssignStmt>) {
                  if (data.place.local.valid()) out[data.place.local.value()] = true;
                } else if constexpr (std::is_same_v<T, mir::ClearStmt>) {
                  if (data.place.local.valid()) out[data.place.local.value()] = true;
                } else if constexpr (std::is_same_v<T, mir::CallStmt>) {
                  if (data.has_destination && data.destination.local.valid()) {
                    out[data.destination.local.value()] = true;
                  }
                } else if constexpr (std::is_same_v<T, mir::DynamicCallStmt>) {
                  if (data.has_destination && data.destination.valid()) {
                    out[data.destination.value()] = true;
                  }
                } else if constexpr (std::is_same_v<T, mir::IndirectCallStmt>) {
                  if (data.has_destination && data.destination.valid()) {
                    out[data.destination.value()] = true;
                  }
                } else if constexpr (std::is_same_v<T, mir::WeakUpgradeStmt>) {
                  if (data.destination.valid()) {
                    out[data.destination.value()] = true;
                  }
                } else if constexpr (std::is_same_v<T, mir::BorrowAcquireStmt>) {
                  if (data.destination.valid()) {
                    out[data.destination.value()] = true;
                  }
                } else if constexpr (std::is_same_v<T, mir::DynamicUpcastStmt>) {
                  if (data.destination.valid()) {
                    out[data.destination.value()] = true;
                  }
                } else if constexpr (std::is_same_v<T, mir::DynamicIsStmt> ||
                                     std::is_same_v<T, mir::DynamicCastStmt>) {
                  if (data.destination.valid()) {
                    out[data.destination.value()] = true;
                  }
                } else if constexpr (std::is_same_v<T, mir::AllocateStmt> ||
                                     std::is_same_v<T, mir::MakeDynamicStmt> ||
                                     std::is_same_v<T, mir::ExceptionPendingStmt> ||
                                     std::is_same_v<T, mir::CatchMatchStmt> ||
                                     std::is_same_v<T, mir::CatchBindStmt>) {
                  if (data.destination.valid()) {
                    out[data.destination.value()] = true;
                  }
                  if constexpr (std::is_same_v<T, mir::CatchBindStmt>) {
                    if (data.value_destination.valid()) {
                      out[data.value_destination.value()] = true;
                    }
                    if (data.tag_destination.valid()) {
                      out[data.tag_destination.value()] = true;
                    }
                  }
                }},
              statement.data);
        }
        if (out != out_sets[b]) {
          out_sets[b] = out;
          changed = true;
        }
      }
      if (++iterations > blocks * 2 + 8) {
        fail("function " + std::to_string(function_index) +
             ": initialization analysis did not converge");
        return;
      }
    }

    for (std::size_t b = 0; b < blocks; ++b) {
      std::vector<bool> initialized = in_sets[b];
      const mir::BasicBlock& block = function.blocks[b];
      for (const mir::Stmt& statement : block.stmts) {
        std::visit(
            [&](const auto& data) {
              using T = std::decay_t<decltype(data)>;
              if constexpr (std::is_same_v<T, mir::AssignStmt>) {
                check_rvalue_initialized(function, function_index, b, data.rvalue, initialized);
                check_place_initialized(function, function_index, b, data.place, initialized,
                                        false);
                if (data.place.local.valid()) initialized[data.place.local.value()] = true;
              } else if constexpr (std::is_same_v<T, mir::ClearStmt>) {
                check_place_initialized(function, function_index, b, data.place, initialized,
                                        false);
                if (data.place.local.valid()) initialized[data.place.local.value()] = true;
              } else if constexpr (std::is_same_v<T, mir::CheckBoundsStmt>) {
                check_operand_initialized(function, function_index, b, data.index, initialized);
              } else if constexpr (std::is_same_v<T, mir::BorrowAcquireStmt>) {
                check_operand_initialized(function, function_index, b, data.value, initialized);
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::BorrowReleaseStmt> ||
                                   std::is_same_v<T, mir::BorrowCheckStmt> ||
                                   std::is_same_v<T, mir::TagCheckStmt>) {
                check_operand_initialized(function, function_index, b, data.value, initialized);
              } else if constexpr (std::is_same_v<T, mir::CheckNullStmt>) {
                check_operand_initialized(function, function_index, b, data.pointer, initialized);
              } else if constexpr (std::is_same_v<T, mir::WeakUpgradeStmt>) {
                check_operand_initialized(function, function_index, b, data.weak, initialized);
                if (data.destination.valid()) initialized[data.destination.value()] = true;
              } else if constexpr (std::is_same_v<T, mir::AllocateStmt>) {
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::FreeObjectStmt>) {
                check_operand_initialized(function, function_index, b, data.value,
                                          initialized);
              } else if constexpr (std::is_same_v<T, mir::MakeDynamicStmt>) {
                check_operand_initialized(function, function_index, b, data.value,
                                          initialized);
                if (data.destination.valid()) initialized[data.destination.value()] = true;
              } else if constexpr (std::is_same_v<T, mir::DynamicUpcastStmt>) {
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::DynamicIsStmt>) {
                if (data.receiver.valid() &&
                    data.receiver.value() < function.locals.size()) {
                  check_operand_initialized(
                      function, function_index, b,
                      mir::Operand{function.locals[data.receiver.value()].type,
                                   mir::Place{data.receiver, {}}},
                      initialized);
                }
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::DynamicCastStmt>) {
                if (data.receiver.valid() &&
                    data.receiver.value() < function.locals.size()) {
                  check_operand_initialized(
                      function, function_index, b,
                      mir::Operand{function.locals[data.receiver.value()].type,
                                   mir::Place{data.receiver, {}}},
                      initialized);
                }
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::DynamicCallStmt>) {
                for (const mir::Operand& arg : data.args) {
                  check_operand_initialized(function, function_index, b, arg, initialized);
                }
                if (data.has_destination && data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::RaiseExceptionStmt>) {
                // No local effects; the failure block branches to a handler.
              } else if constexpr (std::is_same_v<T, mir::ExceptionPendingStmt>) {
                if (data.destination.valid()) initialized[data.destination.value()] = true;
              } else if constexpr (std::is_same_v<T, mir::SetExceptionPendingStmt> ||
                                   std::is_same_v<T, mir::UncaughtCheckStmt>) {
                // No local effects.
              } else if constexpr (std::is_same_v<T, mir::RestoreExceptionPendingStmt>) {
                // Reads the saved bool; no local effects.
              } else if constexpr (std::is_same_v<T, mir::ExceptionStateStmt>) {
                if (data.value.valid()) initialized[data.value.value()] = true;
                if (data.tag.valid()) initialized[data.tag.value()] = true;
              } else if constexpr (std::is_same_v<T, mir::RestoreExceptionStateStmt>) {
                // Reads the saved slots; no local effects.
              } else if constexpr (std::is_same_v<T, mir::ThrowStmt>) {
                if (!data.rethrow) {
                  check_operand_initialized(function, function_index, b, data.value,
                                            initialized);
                } else if (data.raw_value.valid()) {
                  if (data.raw_value.value() < initialized.size() &&
                      !initialized[data.raw_value.value()]) {
                    fail("rethrow: raw value slot is uninitialized");
                  }
                  if (data.tag_from_local && data.tag_local.valid() &&
                      data.tag_local.value() < initialized.size() &&
                      !initialized[data.tag_local.value()]) {
                    fail("rethrow: tag slot is uninitialized");
                  }
                }
              } else if constexpr (std::is_same_v<T, mir::CatchMatchStmt> ||
                                   std::is_same_v<T, mir::CatchBindStmt>) {
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
                if constexpr (std::is_same_v<T, mir::CatchBindStmt>) {
                  if (data.value_destination.valid()) {
                    initialized[data.value_destination.value()] = true;
                  }
                  if (data.tag_destination.valid()) {
                    initialized[data.tag_destination.value()] = true;
                  }
                }
              } else if constexpr (std::is_same_v<T, mir::DelegateEqualsStmt>) {
                check_operand_initialized(function, function_index, b, data.left,
                                          initialized);
                check_operand_initialized(function, function_index, b, data.right,
                                          initialized);
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::DelegateIsNullStmt>) {
                check_operand_initialized(function, function_index, b, data.value,
                                          initialized);
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::DynamicLengthStmt>) {
                check_operand_initialized(function, function_index, b, data.value,
                                          initialized);
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::MakeCapturingDelegateStmt>) {
                for (const mir::Operand& capture : data.captures) {
                  check_operand_initialized(function, function_index, b, capture,
                                            initialized);
                }
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::NewArrayStmt>) {
                check_operand_initialized(function, function_index, b, data.length,
                                          initialized);
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::ArrayElementAddressStmt>) {
                check_operand_initialized(function, function_index, b, data.array,
                                          initialized);
                check_operand_initialized(function, function_index, b, data.index,
                                          initialized);
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::MakeDelegateStmt>) {
                check_operand_initialized(function, function_index, b, data.value,
                                          initialized);
                if (data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::IndirectCallStmt>) {
                check_operand_initialized(function, function_index, b, data.callee,
                                          initialized);
                for (const mir::Operand& arg : data.args) {
                  check_operand_initialized(function, function_index, b, arg, initialized);
                }
                if (data.has_destination && data.destination.valid()) {
                  initialized[data.destination.value()] = true;
                }
              } else if constexpr (std::is_same_v<T, mir::ExternStoreStmt>) {
                check_operand_initialized(function, function_index, b, data.value,
                                          initialized);
              } else if constexpr (std::is_same_v<T, mir::RetainStmt> ||
                                   std::is_same_v<T, mir::ReleaseStmt>) {
                check_operand_initialized(function, function_index, b, data.value,
                                          initialized);
              } else if constexpr (std::is_same_v<T, mir::CheckArithmeticStmt>) {
                check_operand_initialized(function, function_index, b, data.lhs,
                                          initialized);
                check_operand_initialized(function, function_index, b, data.rhs,
                                          initialized);
              } else if constexpr (std::is_same_v<T, mir::CheckFloatToIntStmt>) {
                check_operand_initialized(function, function_index, b, data.value,
                                          initialized);
              } else {
                for (const mir::Operand& arg : data.args) {
                  check_operand_initialized(function, function_index, b, arg, initialized);
                }
                if (data.has_destination && data.destination.local.valid()) {
                  initialized[data.destination.local.value()] = true;
                }
              }
            },
            statement.data);
        if (!error_.empty()) return;
      }

      std::visit(
          [&](const auto& terminator) {
            using T = std::decay_t<decltype(terminator)>;
            if constexpr (std::is_same_v<T, mir::BranchTerminator>) {
              check_operand_initialized(function, function_index, b, terminator.condition,
                                        initialized);
            } else if constexpr (std::is_same_v<T, mir::ReturnTerminator>) {
              if (terminator.has_value) {
                check_operand_initialized(function, function_index, b, terminator.value,
                                          initialized);
              }
            }
          },
          *block.terminator);
      if (!error_.empty()) return;
    }
  }

  // May-analysis over the CFG: every borrow guard acquired on any path must be released
  // before that path reaches a return, and a guard may not be acquired while already active.
  // Edge-state may-analysis over the CFG. A failing check branches before the rest of its
  // block runs, so each fail edge is recorded with the guard state at that check, not the
  // block-end state. Every guard acquired on a path must be released before a return.
  void verify_borrow_guards(const mir::MirFunction& function, std::size_t function_index) {
    const std::size_t blocks = function.blocks.size();
    const std::size_t locals = function.locals.size();
    if (blocks == 0) return;

    const auto for_fail_target = [&](const mir::Stmt& statement, auto&& apply) {
      std::visit(
          [&](const auto& data) {
            using T = std::decay_t<decltype(data)>;
            if constexpr (std::is_same_v<T, mir::CheckBoundsStmt> ||
                          std::is_same_v<T, mir::CheckNullStmt> ||
                          std::is_same_v<T, mir::CheckArithmeticStmt> ||
                          std::is_same_v<T, mir::CheckFloatToIntStmt> ||
                          std::is_same_v<T, mir::BorrowCheckStmt> ||
                          std::is_same_v<T, mir::TagCheckStmt> ||
                          std::is_same_v<T, mir::DynamicCastStmt>) {
              apply(data.fail);
            } else if constexpr (std::is_same_v<T, mir::WeakUpgradeStmt>) {
              if (data.throwing) apply(data.fail);
            } else if constexpr (std::is_same_v<T, mir::NewArrayStmt>) {
              apply(data.arithmetic_fail);
              apply(data.oom_fail);
            }
          },
          statement.data);
    };

    std::vector<std::vector<BlockId>> successors(blocks);
    for (std::size_t b = 0; b < blocks; ++b) {
      const auto add_from = [&](BlockId target) {
        if (target.valid() && target.value() < blocks) {
          successors[b].push_back(target);
        }
      };
      for (const mir::Stmt& statement : function.blocks[b].stmts) {
        for_fail_target(statement, add_from);
      }
      if (!function.blocks[b].terminator) continue;
      std::visit(
          [&](const auto& terminator) {
            using T = std::decay_t<decltype(terminator)>;
            if constexpr (std::is_same_v<T, mir::GotoTerminator>) {
              add_from(terminator.target);
            } else if constexpr (std::is_same_v<T, mir::BranchTerminator>) {
              add_from(terminator.then_block);
              add_from(terminator.else_block);
            }
          },
          *function.blocks[b].terminator);
    }

    std::vector<bool> reachable(blocks, false);
    reachable[function.entry.value()] = true;
    std::vector<std::uint32_t> worklist{function.entry.value()};
    while (!worklist.empty()) {
      const std::uint32_t b = worklist.back();
      worklist.pop_back();
      if (b >= blocks) continue;
      for (BlockId next : successors[b]) {
        if (next.value() >= blocks || reachable[next.value()]) continue;
        reachable[next.value()] = true;
        worklist.push_back(next.value());
      }
    }

    std::vector<std::vector<bool>> in_maybe(blocks, std::vector<bool>(locals, false));
    bool changed = true;
    std::size_t iterations = 0;
    while (changed) {
      changed = false;
      std::vector<std::vector<bool>> next(blocks, std::vector<bool>(locals, false));
      const auto merge = [&](BlockId target, const std::vector<bool>& state) {
        if (!target.valid() || target.value() >= blocks) return;
        std::vector<bool>& target_state = next[target.value()];
        for (std::size_t i = 0; i < locals; ++i) {
          target_state[i] = target_state[i] || state[i];
        }
      };
      for (std::size_t b = 0; b < blocks; ++b) {
        if (!reachable[b]) continue;
        std::vector<bool> state = in_maybe[b];
        for (const mir::Stmt& statement : function.blocks[b].stmts) {
          for_fail_target(statement, [&](BlockId target) { merge(target, state); });
          if (const auto* acquire =
                  std::get_if<mir::BorrowAcquireStmt>(&statement.data)) {
            if (acquire->destination.valid() &&
                acquire->destination.value() < locals) {
              state[acquire->destination.value()] = true;
            }
          } else if (const auto* release =
                         std::get_if<mir::BorrowReleaseStmt>(&statement.data)) {
            const auto* place = std::get_if<mir::Place>(&release->value.value);
            if (place != nullptr && place->projections.empty() &&
                place->local.valid() && place->local.value() < locals) {
              state[place->local.value()] = false;
            }
          }
        }
        if (!function.blocks[b].terminator) continue;
        std::visit(
            [&](const auto& terminator) {
              using T = std::decay_t<decltype(terminator)>;
              if constexpr (std::is_same_v<T, mir::GotoTerminator>) {
                merge(terminator.target, state);
              } else if constexpr (std::is_same_v<T, mir::BranchTerminator>) {
                merge(terminator.then_block, state);
                merge(terminator.else_block, state);
              }
            },
            *function.blocks[b].terminator);
      }
      if (next != in_maybe) {
        in_maybe = std::move(next);
        changed = true;
      }
      if (++iterations > blocks * 4 + 16) {
        fail("function " + std::to_string(function_index) +
             ": borrow guard analysis did not converge");
        return;
      }
    }

    for (std::size_t b = 0; b < blocks; ++b) {
      if (!reachable[b]) continue;
      std::vector<bool> state = in_maybe[b];
      for (const mir::Stmt& statement : function.blocks[b].stmts) {
        if (const auto* acquire =
                std::get_if<mir::BorrowAcquireStmt>(&statement.data)) {
          if (!acquire->destination.valid() ||
              acquire->destination.value() >= locals) {
            continue;
          }
          if (state[acquire->destination.value()]) {
            fail("function " + std::to_string(function_index) + ", block " +
                 std::to_string(b) + ": borrow guard acquired twice");
            return;
          }
          state[acquire->destination.value()] = true;
        } else if (const auto* release =
                       std::get_if<mir::BorrowReleaseStmt>(&statement.data)) {
          const auto* place = std::get_if<mir::Place>(&release->value.value);
          if (place == nullptr || !place->projections.empty() ||
              !place->local.valid() || place->local.value() >= locals ||
              !function.locals[place->local.value()].is_borrow_guard) {
            continue;
          }
          // Releasing an inactive guard is a defined no-op: the slot is null before the
          // acquire and after the release. Only an acquired-but-never-released guard is
          // unsafe; a release on an inactive slot is accepted.
          state[place->local.value()] = false;
        }
      }
      if (!function.blocks[b].terminator ||
          !std::holds_alternative<mir::ReturnTerminator>(
              *function.blocks[b].terminator)) {
        continue;
      }
      for (std::size_t i = 0; i < locals; ++i) {
        if (function.locals[i].is_borrow_guard && state[i]) {
          fail("function " + std::to_string(function_index) + ", block " +
               std::to_string(b) + ": borrow guard not released before return");
          return;
        }
      }
    }
  }

  void check_place_initialized(const mir::MirFunction& /*function*/, std::size_t function_index,
                               std::size_t block_index, const mir::Place& place,
                               const std::vector<bool>& initialized, bool require_root) {
    if (require_root) {
      if (!place.local.valid() || place.local.value() >= initialized.size()) return;
      if (!initialized[place.local.value()]) {
        fail("function " + std::to_string(function_index) + ", block " +
             std::to_string(block_index) + ": read of uninitialized local " +
             std::to_string(place.local.value()));
        return;
      }
    }
    // Every projected index is read while the place is addressed, including write-only
    // destinations: `a[i] = v` must not use an uninitialized `i`.
    for (const mir::Projection& projection : place.projections) {
      if (!projection.index.valid()) continue;
      if (projection.index.value() >= initialized.size()) return;
      if (!initialized[projection.index.value()]) {
        fail("function " + std::to_string(function_index) + ", block " +
             std::to_string(block_index) + ": index local " +
             std::to_string(projection.index.value()) + " is uninitialized");
        return;
      }
    }
  }

  void check_operand_initialized(const mir::MirFunction& function, std::size_t function_index,
                                 std::size_t block_index, const mir::Operand& operand,
                                 const std::vector<bool>& initialized) {
    const auto* place = std::get_if<mir::Place>(&operand.value);
    if (place == nullptr) return;
    check_place_initialized(function, function_index, block_index, *place, initialized, true);
  }

  void check_rvalue_initialized(const mir::MirFunction& function, std::size_t function_index,
                                std::size_t block_index, const mir::Rvalue& rvalue,
                                const std::vector<bool>& initialized) {
    std::visit(
        [&](const auto& value) {
          using T = std::decay_t<decltype(value)>;
          if constexpr (std::is_same_v<T, mir::Operand>) {
            check_operand_initialized(function, function_index, block_index, value, initialized);
          } else if constexpr (std::is_same_v<T, mir::UnaryRvalue>) {
            check_operand_initialized(function, function_index, block_index, value.operand,
                                      initialized);
          } else if constexpr (std::is_same_v<T, mir::BinaryRvalue>) {
            check_operand_initialized(function, function_index, block_index, value.lhs,
                                      initialized);
            check_operand_initialized(function, function_index, block_index, value.rhs,
                                      initialized);
          } else if constexpr (std::is_same_v<T, mir::AddressRvalue>) {
            check_place_initialized(function, function_index, block_index, value.place,
                                    initialized, true);
          } else if constexpr (std::is_same_v<T, mir::GlobalAddressRvalue> ||
                               std::is_same_v<T, mir::ExternGlobalRvalue> ||
                               std::is_same_v<T, mir::FunctionAddressRvalue> ||
                               std::is_same_v<T, mir::ZeroRvalue>) {
            // No operands to check.
          } else {
            check_operand_initialized(function, function_index, block_index, value.operand,
                                      initialized);
          }
        },
        rvalue);
  }

  const mir::MirUnit& unit_;
  const TypeTable& types_;
  const std::unordered_set<std::uint32_t>* dtor_types_;
  MirVerifyOptions options_;
  std::string error_;
};

}  // namespace

std::optional<std::string> verify_mir(const mir::MirUnit& unit, const TypeTable& types,
                                     const std::unordered_set<std::uint32_t>* dtor_types,
                                     MirVerifyOptions options) {
  return Verifier(unit, types, dtor_types, options).run();
}

}  // namespace muc
