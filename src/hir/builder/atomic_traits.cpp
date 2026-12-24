// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      atomic operand predicates (atomic_scalar / atomic_integer)
// not:       atomic builtins, HIR/MIR lowering, codegen
// pass:      sema → hir
// concept:   compile-time predicates

#include "hir/hir_builder.hpp"

namespace muc {

bool HirBuilder::type_atomic_scalar(TypeId type) const {
  if (!types_.valid(type) || types_.is_error(type)) return false;
  if (types_.is_const(type)) return false;
  switch (types_.kind(type)) {
    case TypeKind::Byte:
    case TypeKind::Char:
    case TypeKind::Short:
    case TypeKind::UShort:
    case TypeKind::Int:
    case TypeKind::UInt:
    case TypeKind::Long:
    case TypeKind::ULong:
    case TypeKind::Bool:
    case TypeKind::Pointer: return true;
    default: return false;
  }
}

bool HirBuilder::type_atomic_integer(TypeId type) const {
  if (!types_.valid(type) || types_.is_error(type)) return false;
  if (types_.is_const(type)) return false;
  switch (types_.kind(type)) {
    case TypeKind::Byte:
    case TypeKind::Char:
    case TypeKind::Short:
    case TypeKind::UShort:
    case TypeKind::Int:
    case TypeKind::UInt:
    case TypeKind::Long:
    case TypeKind::ULong: return true;
    default: return false;
  }
}

}  // namespace muc
