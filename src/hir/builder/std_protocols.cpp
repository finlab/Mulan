// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      intrinsic IEqual/IHash conformances and builtin protocol call lowering
// not:       general method resolution or interface conformance tables
// pass:      sema → hir
// concept:   standard protocol intrinsics

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/string_interner.hpp"
#include "hir/hir_references.hpp"
#include "load/unit_loader.hpp"

namespace muc {

using namespace hir_detail;

bool HirBuilder::intrinsic_protocol_conforms(TypeId type, TypeId interface_type) const {
  const TypeId base = types_.unqualified(type);
  if (!types_.valid(base) || types_.is_error(base)) return false;
  const bool equality = interface_is_std(interface_type, "std.interfaces", "IEqual");
  const bool hashing = interface_is_std(interface_type, "std.hash", "IHash");
  if (!equality && !hashing) return false;
  if (is_string_type(base)) return true;
  return types_.is_bool(base) || types_.is_integer(base) || types_.is_enum(base);
}

bool HirBuilder::build_builtin_protocol_call(const ast::CallExpr& call,
                                             const ast::FieldExpr& member,
                                             const hir::HirPlace& receiver,
                                             TypeId receiver_type, Span span,
                                             HirExprId* result) {
  if (!building_generic_body_) return false;
  const std::string_view method = interner_.view(member.field);
  if (method != "equals" && method != "hash") return false;
  const TypeId base = types_.unqualified(receiver_type);
  if (!types_.is_bool(base) && !types_.is_integer(base) && !types_.is_enum(base)) {
    return false;
  }
  if (!call.type_args.empty() || !call.value_args.empty()) {
    error(span, DiagId::SemaTypeMismatch,
          "method '" + std::string(method) + "' is not generic");
    *result = make_error(span);
    return true;
  }
  const TypeId value_type =
      types_.is_enum(base) ? types_.enum_underlying(base) : base;
  if (method == "equals") {
    if (call.args.size() != 1) {
      error(span, DiagId::SemaArgumentCount,
            "method 'equals' expects 1 argument, got " +
                std::to_string(call.args.size()));
      *result = make_error(span);
      return true;
    }
    HirExprId recv = unit_.add_expr(place_type(receiver), span,
                                    hir::HirPlaceRead{receiver});
    recv = coerce(recv, base, span);
    if (types_.is_error(unit_.expr(recv).type)) {
      *result = recv;
      return true;
    }
    // IEqual.equals takes `const ref Self`: bind the argument like a normal call so
    // rvalues/move expressions are rejected and lvalues/implicit conversions behave the
    // same as for any other IEqual implementation, then read the bound value.
    const hir::HirLocal other_param{InternedString{}, types_.pointer_to(base), true,
                                    true, span, true, hir::ParamMode::ConstRef};
    HirExprId arg_ptr = build_argument(*call.args[0], other_param, span);
    if (types_.is_error(unit_.expr(arg_ptr).type)) {
      *result = arg_ptr;
      return true;
    }
    const LocalId arg_local = add_local(
        interner_.intern("$eq_arg" + std::to_string(match_counter_++)),
        types_.pointer_to(base), false, false, span, false);
    pending_stmts_.push_back(
        unit_.add_stmt(span, hir::HirLocalDecl{arg_local, arg_ptr}));
    hir::HirPlace arg_place{arg_local, {}};
    arg_place.projections.push_back(hir::HirProjection{
        hir::HirProjection::Kind::Deref, HirExprId{}, 0});
    HirExprId arg = unit_.add_expr(base, span, hir::HirPlaceRead{arg_place});
    if (types_.is_enum(base)) {
      recv = unit_.add_expr(value_type, span, hir::HirCast{recv});
      arg = unit_.add_expr(value_type, span, hir::HirCast{arg});
    }
    *result = unit_.add_expr(types_.bool_type(), span,
                             hir::HirBinary{BinaryOp::Equal, recv, arg});
    return true;
  }

  // IHash.hash(ref Hasher): lower to the std.hash compiler-contract helper for the
  // concrete builtin type (the body calls the matching Hasher.write_* method).
  if (call.args.size() != 1) {
    error(span, DiagId::SemaArgumentCount,
          "method 'hash' expects 1 argument, got " +
              std::to_string(call.args.size()));
    *result = make_error(span);
    return true;
  }
  TypeId hasher_type{};
  const auto hasher_symbols = type_symbols_.find(interner_.intern("Hasher"));
  if (hasher_symbols != type_symbols_.end()) {
    for (const TypeSymbol& symbol : hasher_symbols->second) {
      if (symbol.unit < programs_.size() && programs_[symbol.unit] != nullptr &&
          programs_[symbol.unit]->unit_name == "std.hash") {
        hasher_type = symbol.type;
        break;
      }
    }
  }
  if (!hasher_type.valid()) {
    error(span, DiagId::SemaUnsupported,
          "compiler intrinsic IHash requires the 'std.hash' unit with 'Hasher'");
    *result = make_error(span);
    return true;
  }
  const char* helper_name = nullptr;
  switch (types_.kind(value_type)) {
    case TypeKind::Bool: helper_name = "__hash_bool"; break;
    case TypeKind::Byte: helper_name = "__hash_byte"; break;
    case TypeKind::Char: helper_name = "__hash_char"; break;
    case TypeKind::Short: helper_name = "__hash_short"; break;
    case TypeKind::UShort: helper_name = "__hash_ushort"; break;
    case TypeKind::Int: helper_name = "__hash_int"; break;
    case TypeKind::UInt: helper_name = "__hash_uint"; break;
    case TypeKind::Long: helper_name = "__hash_long"; break;
    case TypeKind::ULong: helper_name = "__hash_ulong"; break;
    case TypeKind::ISize: helper_name = "__hash_isize"; break;
    case TypeKind::USize: helper_name = "__hash_usize"; break;
    default: break;
  }
  FuncId helper{};
  if (helper_name != nullptr) {
    const auto found = function_symbols_.find(interner_.intern(helper_name));
    if (found != function_symbols_.end()) {
      for (const FunctionSymbol& symbol : found->second) {
        if (!symbol.id.valid()) continue;
        if (symbol.unit >= programs_.size() || programs_[symbol.unit] == nullptr) {
          continue;
        }
        if (programs_[symbol.unit]->unit_name != "std.hash") continue;
        helper = symbol.id;
        break;
      }
    }
  }
  if (!helper.valid()) {
    error(span, DiagId::SemaUnsupported,
          "compiler intrinsic IHash helper for '" + std::string(types_.name(base)) +
              "' is not available in 'std.hash'");
    *result = make_error(span);
    return true;
  }
  HirExprId recv = unit_.add_expr(place_type(receiver), span,
                                  hir::HirPlaceRead{receiver});
  recv = coerce(recv, base, span);
  if (types_.is_error(unit_.expr(recv).type)) {
    *result = recv;
    return true;
  }
  if (types_.is_enum(base)) {
    recv = unit_.add_expr(value_type, span, hir::HirCast{recv});
  }
  const hir::HirLocal state_param{InternedString{}, types_.pointer_to(hasher_type),
                                   true, false, span, true, hir::ParamMode::Ref};
  HirExprId state_arg = build_argument(*call.args[0], state_param, span);
  if (types_.is_error(unit_.expr(state_arg).type)) {
    *result = state_arg;
    return true;
  }
  std::vector<HirExprId> args;
  args.push_back(state_arg);
  args.push_back(recv);
  note_call_arguments(helper, 0, args, span);
  *result = unit_.add_expr(unit_.function(helper).return_type, span,
                           hir::HirCall{helper, std::move(args)});
  return true;
}

}  // namespace muc
