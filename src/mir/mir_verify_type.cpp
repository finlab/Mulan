// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      type and place queries used by the verification rules
// not:       the per-function verification passes
// pass:      mir
// concept:   MIR verification

#include "mir/mir_verify_internal.hpp"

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
namespace mir_verify_detail {

  [[nodiscard]] bool Verifier::contains_user_destructor(TypeId type) const {
    if (dtor_types_ == nullptr || !types_.valid(type)) return false;
    if (types_.is_const(type)) return contains_user_destructor(types_.unqualified(type));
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


  [[nodiscard]] bool Verifier::release_needed(TypeId type) const {
    return types_.needs_lifecycle(type) || contains_user_destructor(type);
  }


  [[nodiscard]] std::optional<TypeId> Verifier::place_type(const mir::MirFunction& function,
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


  bool Verifier::check_operand(const mir::MirFunction& function, const mir::Operand& operand,
                     const char* where, bool allow_void) {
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
            if (!types_.is_integer(operand.type) && !types_.is_enum(operand.type) &&
                !types_.is_type_info(operand.type)) {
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
                    types_.char_type() ||
                !types_.is_const(types_.info(operand.type).element)) {
              return fail(std::string(where) +
                          ": C string constant with a non-const-char-pointer type");
            }
            return true;
          } else if constexpr (std::is_same_v<T, mir::NullConstant>) {
            if (!types_.is_null(operand.type) && !types_.is_pointer(operand.type) &&
                !types_.is_function_pointer(operand.type) &&
                !types_.is_delegate(operand.type) && !types_.is_class(operand.type) &&
                !types_.is_dynamic_array(operand.type) &&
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


  bool Verifier::rvalue_type(const mir::MirFunction& function, const mir::Rvalue& rvalue, TypeId* out,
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
                value.array_adopt
                    ? (types_.is_pointer(value.operand.type) &&
                       types_.is_dynamic_array(value.to))
                    : (value.explicit_cast
                           ? types_.explicitly_convertible(value.operand.type, value.to)
                           : types_.implicitly_convertible(value.operand.type, value.to));
            if (!allowed) return fail(std::string(where) + ": conversion is not allowed");
            *out = value.to;
            return true;
          }
        },
        rvalue);
  }


  void Verifier::append_projection_key(std::string& path, const mir::Projection& projection) {
    path += static_cast<char>('a' + static_cast<int>(projection.kind));
    path += ',';
    path += std::to_string(projection.field);
    path += ',';
    path += std::to_string(projection.payload_index);
    path += ',';
    path += std::to_string(projection.index.valid() ? projection.index.value() : ~0u);
    path += ';';
  }


  [[nodiscard]] std::string Verifier::place_path(const mir::Place& place) {
    std::string path;
    for (const mir::Projection& projection : place.projections) {
      append_projection_key(path, projection);
    }
    return path;
  }


  [[nodiscard]] std::optional<MirLocalId> Verifier::simple_place_local(
      const mir::Operand& operand) {
    const auto* place = std::get_if<mir::Place>(&operand.value);
    if (place == nullptr || !place->projections.empty()) return std::nullopt;
    return place->local;
  }


  [[nodiscard]] std::optional<TypeId> Verifier::lenient_place_type(const mir::MirFunction& function,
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


  bool Verifier::require_place_checks(const mir::MirFunction& function, const mir::Place& place,
                            bool unsafe, const Verifier::CheckState& state) {
    mir::Place prefix{place.local, {}};
    std::optional<TypeId> prefix_type = local_type(function, place.local);
    std::string path;
    for (const mir::Projection& projection : place.projections) {
      if (projection.kind == mir::Projection::Kind::Index ||
          projection.kind == mir::Projection::Kind::DynamicIndex) {
        if (!unsafe && options_.bounds_checks) {
          bool statically_safe = false;
          if (projection.kind == mir::Projection::Kind::Index) {
            const std::optional<std::uint64_t> constant =
                constant_of(state, projection.index.value());
            if (prefix_type.has_value() && types_.kind(*prefix_type) == TypeKind::Array &&
                constant.has_value()) {
              const std::int64_t value = static_cast<std::int64_t>(*constant);
              statically_safe = value >= 0 &&
                                static_cast<std::uint64_t>(value) <
                                    types_.info(*prefix_type).length;
            }
          }
          if (!statically_safe) {
            const CheckKey key{CheckKey::Kind::Bounds, prefix.local.value(), path,
                               projection.index.valid() ? projection.index.value() : 0};
            if (!check_key_available(state, key)) {
              return fail("indexed access without a preceding bounds check");
            }
          }
        }
      } else if (projection.kind == mir::Projection::Kind::Deref ||
                 projection.kind == mir::Projection::Kind::PtrIndex) {
        const bool class_deref = projection.kind == mir::Projection::Kind::Deref &&
                                 prefix_type.has_value() && types_.is_class(*prefix_type);
        if (class_deref) {
          if (!unsafe && options_.null_checks) {
            const bool receiver_only =
                prefix.projections.empty() && prefix.local.valid() &&
                prefix.local.value() < function.locals.size() &&
                function.locals[prefix.local.value()].is_receiver;
            if (!receiver_only) {
              const CheckKey key{CheckKey::Kind::Null, prefix.local.value(), path, ~0u};
              if (!check_key_available(state, key)) {
                return fail("class dereference without a preceding null check");
              }
            }
          }
        } else if (!unsafe && !projection.trusted) {
          // A raw pointer dereference (including `p[i]`) is an unsafe operation. `ref`
          // parameters, method receivers, and compiler-managed pointers are safe by
          // contract; `unsafe promote *p` dereferences are safe by the author assertion;
          // everything else needs an explicit unsafe statement.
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
      append_projection_key(path, projection);
      // Advance the prefix type one projection at a time: recomputing the whole prefix
      // type and path for every projection made long access chains cubic.
      if (!prefix_type.has_value()) continue;
      TypeId type = *prefix_type;
      if (!types_.valid(type)) {
        prefix_type = std::nullopt;
        continue;
      }
      switch (projection.kind) {
        case mir::Projection::Kind::Index:
          prefix_type = types_.kind(type) == TypeKind::Array
                            ? std::optional<TypeId>(types_.info(type).element)
                            : std::nullopt;
          break;
        case mir::Projection::Kind::DynamicIndex:
          prefix_type = types_.kind(type) == TypeKind::DynamicArray
                            ? std::optional<TypeId>(types_.info(type).element)
                            : std::nullopt;
          break;
        case mir::Projection::Kind::Deref:
        case mir::Projection::Kind::PtrIndex:
          if (types_.is_class(type)) break;
          prefix_type = types_.is_pointer(type)
                            ? std::optional<TypeId>(types_.info(type).element)
                            : std::nullopt;
          break;
        case mir::Projection::Kind::Field: {
          const TypeKind kind = types_.kind(type);
          if ((kind != TypeKind::Struct && kind != TypeKind::Union &&
               kind != TypeKind::Class) ||
              projection.field >= types_.info(type).fields.size()) {
            prefix_type = std::nullopt;
            break;
          }
          prefix_type = types_.info(type).fields[projection.field].type;
          break;
        }
        case mir::Projection::Kind::VariantTag:
          prefix_type = types_.int_type();
          break;
        case mir::Projection::Kind::VariantPayload: {
          if (types_.kind(type) != TypeKind::Variant) {
            prefix_type = std::nullopt;
            break;
          }
          const TypeInfo& info = types_.info(type);
          if (projection.field >= info.alternatives.size() ||
              projection.payload_index >=
                  info.alternatives[projection.field].payload.size()) {
            prefix_type = std::nullopt;
            break;
          }
          prefix_type = info.alternatives[projection.field].payload[projection.payload_index];
          break;
        }
      }
    }
    return true;
  }


  [[nodiscard]] std::uint64_t Verifier::type_bytes(TypeId type) const {
    if (!types_.valid(type)) return 0;
    const TypeInfo& info = types_.info(type);
    return info.bits == 0 ? 0 : (info.bits + 7) / 8;
  }

}  // namespace mir_verify_detail
}  // namespace muc
