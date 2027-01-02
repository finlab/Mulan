// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      comptime environment, manifest constants, and string-literal lowering
// not:       C++-level build configuration
// pass:      sema → hir
// concept:   comptime and manifest constants

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

#include "base/integer_ops.hpp"
#include "base/parse.hpp"
#include "base/string_interner.hpp"
#include "base/string_literal.hpp"
#include "hir/hir_references.hpp"
#include "load/unit_loader.hpp"

namespace muc {

using namespace hir_detail;

bool HirBuilder::unit_uses_comptime() const {
  if (current_unit_ >= programs_.size() || programs_[current_unit_] == nullptr) return false;
  for (const ast::UseDecl& use : programs_[current_unit_]->uses) {
    if (use.name == "std.comptime") return true;
  }
  return false;
}

std::optional<TypeId> HirBuilder::comptime_enum_type(std::string_view name) {
  if (comptime_target_ == nullptr || !unit_uses_comptime()) return std::nullopt;
  std::vector<std::pair<std::string, std::int64_t>> variants;
  if (name == "TargetOS") {
    variants = {{"Windows", 0}, {"Linux", 1}, {"MacOS", 2}};
  } else if (name == "TargetArch") {
    variants = {{"X86_64", 0}, {"AArch64", 1}};
  } else if (name == "TargetABI") {
    variants = {{"MSVC", 0}, {"UCRT", 1}, {"GNU", 2}, {"Musl", 3}, {"None", 4}};
  } else if (name == "Endianness") {
    variants = {{"Little", 0}, {"Big", 1}};
  } else {
    return std::nullopt;
  }
  const std::string key = "std.comptime." + std::string(name);
  if (const auto found = comptime_enum_types_.find(key); found != comptime_enum_types_.end()) {
    return found->second;
  }
  const TypeId type = types_.enum_type(key, std::string(name), variants);
  comptime_enum_types_.emplace(key, type);
  return type;
}

std::optional<HirBuilder::ManifestConstant> HirBuilder::comptime_constant(InternedString name) {
  if (comptime_target_ == nullptr || comptime_build_ == nullptr || !unit_uses_comptime()) {
    return std::nullopt;
  }
  const std::string_view text = interner_.view(name);
  const auto make_value = [&](TypeId type, ManifestConstant::Kind kind,
                              std::int64_t value) -> ManifestConstant {
    ManifestConstant constant;
    constant.type = type;
    constant.kind = kind;
    constant.integer = value;
    return constant;
  };
  if (text == "target_os") {
    const auto type = comptime_enum_type("TargetOS");
    if (!type) return std::nullopt;
    const int value = comptime_target_->os == Os::Windows ? 0
                      : comptime_target_->os == Os::Linux ? 1
                                                          : 2;
    return make_value(*type, ManifestConstant::Kind::Integer, value);
  }
  if (text == "target_arch") {
    const auto type = comptime_enum_type("TargetArch");
    if (!type) return std::nullopt;
    const int value = comptime_target_->arch == Arch::X86_64 ? 0 : 1;
    return make_value(*type, ManifestConstant::Kind::Integer, value);
  }
  if (text == "target_abi") {
    const auto type = comptime_enum_type("TargetABI");
    if (!type) return std::nullopt;
    int value = 4;  // None
    switch (comptime_target_->abi) {
      case Abi::Msvc: value = 0; break;
      case Abi::Ucrt: value = 1; break;
      case Abi::Gnu: value = 2; break;
      case Abi::Musl: value = 3; break;
      case Abi::None: value = 4; break;
      // Mulan's `TargetABI` has no Darwin spelling; macOS reports None.
      case Abi::Darwin: value = 4; break;
    }
    return make_value(*type, ManifestConstant::Kind::Integer, value);
  }
  if (text == "target_pointer_bits") {
    return make_value(types_.isize_type(), ManifestConstant::Kind::Integer,
                      static_cast<std::int64_t>(comptime_target_->pointer_bits));
  }
  if (text == "target_endianness") {
    const auto type = comptime_enum_type("Endianness");
    if (!type) return std::nullopt;
    const int value = comptime_target_->endianness == Endianness::Little ? 0 : 1;
    return make_value(*type, ManifestConstant::Kind::Integer, value);
  }
  if (text == "is_debug_build") {
    return make_value(types_.bool_type(), ManifestConstant::Kind::Bool,
                      comptime_build_->mode == BuildMode::Debug ? 1 : 0);
  }
  if (text == "is_single_threaded") {
    return make_value(types_.bool_type(), ManifestConstant::Kind::Bool,
                      comptime_build_->single_thread ? 1 : 0);
  }
  return std::nullopt;
}

std::optional<std::string> HirBuilder::define_name_arg(const ast::Expr& expr) {
  const ast::Expr* argument = &expr;
  while (argument->kind == ast::NodeKind::Paren) {
    argument = static_cast<const ast::ParenExpr&>(*argument).inner;
  }
  if (argument->kind != ast::NodeKind::StringLiteral) {
    error(argument->span, DiagId::SemaInvalidOperand,
          "the define name must be a string literal");
    return std::nullopt;
  }
  const auto& literal = static_cast<const ast::StringLiteral&>(*argument);
  if (literal.prefix != StringPrefix::None && literal.prefix != StringPrefix::Raw) {
    error(argument->span, DiagId::SemaInvalidOperand,
          "the define name must be a plain or raw string literal");
    return std::nullopt;
  }
  const std::optional<std::string> name =
      decode_string_literal(std::string_view(literal.text));
  if (!name.has_value()) {
    error(argument->span, DiagId::SemaInvalidOperand, "malformed define name literal");
    return std::nullopt;
  }
  return *name;
}

std::optional<HirExprId> HirBuilder::build_define_call(const ast::CallExpr& call) {
  if (call.callee == nullptr || call.callee->kind != ast::NodeKind::Identifier) {
    return std::nullopt;
  }
  const auto& callee = static_cast<const ast::IdentifierExpr&>(*call.callee);
  const std::string_view name = interner_.view(callee.name);
  if (name != "is_defined" && name != "get_define_int" && name != "get_define_string") {
    return std::nullopt;
  }
  if (!unit_uses_comptime()) return std::nullopt;
  if (call.args.size() != 1) {
    error(call.span, DiagId::SemaArgumentCount,
          "'" + std::string(name) + "' expects one define-name argument");
    return make_error(call.span);
  }
  const auto define_name = define_name_arg(*call.args[0]);
  if (!define_name.has_value()) return make_error(call.span);

  bool defined = false;
  std::string value;
  if (comptime_defines_ != nullptr) {
    const auto found = comptime_defines_->find(*define_name);
    if (found != comptime_defines_->end()) {
      defined = true;
      value = found->second;
    }
  }
  if (name == "is_defined") {
    return unit_.add_expr(types_.bool_type(), call.span, hir::HirBoolLiteral{defined});
  }
  if (name == "get_define_string") {
    return build_string_literal(value, call.span);
  }
  std::int64_t number = 0;
  if (defined) {
    const auto parsed = parse_define_long(value);
    if (!parsed.has_value()) {
      error(call.span, DiagId::SemaInvalidOperand,
            "define '" + *define_name + "' is not a valid 'long' literal");
      return make_error(call.span);
    }
    number = *parsed;
  }
  return unit_.add_expr(types_.long_type(), call.span,
                        hir::HirIntLiteral{static_cast<std::uint64_t>(number)});
}

std::optional<HirBuilder::ManifestConstant> HirBuilder::eval_define_call(
    const ast::CallExpr& call) {
  if (call.callee == nullptr || call.callee->kind != ast::NodeKind::Identifier) {
    return std::nullopt;
  }
  const auto& callee = static_cast<const ast::IdentifierExpr&>(*call.callee);
  const std::string_view name = interner_.view(callee.name);
  if (name != "is_defined" && name != "get_define_int" && name != "get_define_string") {
    return std::nullopt;
  }
  if (!unit_uses_comptime()) return std::nullopt;
  if (call.args.size() != 1) {
    manifest_error_reported_ = true;
    error(call.span, DiagId::SemaArgumentCount,
          "'" + std::string(name) + "' expects one define-name argument");
    return std::nullopt;
  }
  const auto define_name = define_name_arg(*call.args[0]);
  if (!define_name.has_value()) {
    manifest_error_reported_ = true;
    return std::nullopt;
  }
  bool defined = false;
  std::string value;
  if (comptime_defines_ != nullptr) {
    const auto found = comptime_defines_->find(*define_name);
    if (found != comptime_defines_->end()) {
      defined = true;
      value = found->second;
    }
  }
  ManifestConstant constant;
  if (name == "is_defined") {
    constant.type = types_.bool_type();
    constant.kind = ManifestConstant::Kind::Bool;
    constant.integer = defined ? 1 : 0;
    return constant;
  }
  if (name == "get_define_string") {
    constant.type = string_type_;
    constant.kind = ManifestConstant::Kind::String;
    constant.literal = &call;
    return constant;
  }
  constant.type = types_.long_type();
  constant.kind = ManifestConstant::Kind::Integer;
  if (defined) {
    const auto parsed = parse_define_long(value);
    if (!parsed.has_value()) {
      manifest_error_reported_ = true;
      error(call.span, DiagId::SemaInvalidOperand,
            "define '" + *define_name + "' is not a valid 'long' literal");
      return std::nullopt;
    }
    constant.integer = *parsed;
  }
  return constant;
}

std::optional<TypeId> HirBuilder::sizeof_operand_type(const ast::Expr& expr) {
  if (expr.kind == ast::NodeKind::Identifier) {
    const auto& identifier = static_cast<const ast::IdentifierExpr&>(expr);
    // A generic type parameter stands for its instantiated type (`sizeof(T)`).
    if (const auto bound = type_bindings_.find(identifier.name);
        bound != type_bindings_.end()) {
      return bound->second;
    }
    if (const auto type = peek_type(interner_.view(identifier.name)); type.has_value()) {
      return type;
    }
    if (const auto alias = find_alias(interner_.view(identifier.name), expr.span);
        alias.has_value()) {
      return expand_alias(*alias, {}, {}, expr.span);
    }
  }
  // `sizeof(unit.Type)`: a unit-qualified type name parses as a field chain but is a type
  // operand (S02.3.R09). A local or exported value keeps the expression path.
  if (expr.kind == ast::NodeKind::Field) {
    if (const auto qualified = split_qualified_name(expr, expr.span, false);
        qualified.has_value() && qualified->trailing.size() == 1) {
      const InternedString name = qualified->trailing[0];
      const auto found = type_symbols_.find(name);
      if (found != type_symbols_.end()) {
        for (const TypeSymbol& symbol : found->second) {
          if (symbol.unit != qualified->unit) continue;
          if (symbol.visibility == ast::Visibility::Private) continue;
          return symbol.type;
        }
      }
      const std::string alias_name(interner_.view(name));
      if (const auto alias = aliases_.find(alias_name); alias != aliases_.end()) {
        for (const AliasSymbol& symbol : alias->second) {
          if (symbol.unit != qualified->unit) continue;
          if (symbol.visibility == ast::Visibility::Private) continue;
          return expand_alias(symbol, {}, {}, expr.span);
        }
      }
    }
  }
  // `sizeof(S[4])` / `typeof(Alias[2])`: the parser reads the operand as an index
  // expression; when the base names a type and every index is a positive integer constant,
  // it is a static-array type operand (suffixes fold outermost-first, like a type spelling).
  if (expr.kind == ast::NodeKind::Index) {
    std::vector<std::uint64_t> lengths;
    const ast::Expr* base = &expr;
    bool index_only = true;
    while (base->kind == ast::NodeKind::Index) {
      const auto& index = static_cast<const ast::IndexExpr&>(*base);
      if (index.index == nullptr || !index.extra_indices.empty()) {
        index_only = false;
        break;
      }
      const auto value = eval_manifest(*index.index);
      if (!value.has_value() || value->kind != ManifestConstant::Kind::Integer ||
          value->integer <= 0 ||
          static_cast<std::uint64_t>(value->integer) >
              std::numeric_limits<std::uint32_t>::max()) {
        index_only = false;
        break;
      }
      lengths.push_back(static_cast<std::uint64_t>(value->integer));
      base = index.base;
    }
    if (index_only && base != nullptr) {
      std::optional<TypeId> element;
      if (base->kind == ast::NodeKind::Identifier) {
        const auto& identifier = static_cast<const ast::IdentifierExpr&>(*base);
        if (const auto bound = type_bindings_.find(identifier.name);
            bound != type_bindings_.end()) {
          element = bound->second;
        } else if (const auto type = peek_type(interner_.view(identifier.name));
                   type.has_value()) {
          element = type;
        } else if (const auto alias = find_alias(interner_.view(identifier.name),
                                                 base->span);
                   alias.has_value()) {
          element = expand_alias(*alias, {}, {}, base->span);
        }
      } else if (base->kind == ast::NodeKind::Field) {
        if (const auto qualified = split_qualified_name(*base, base->span, false);
            qualified.has_value() && qualified->trailing.size() == 1) {
          const InternedString name = qualified->trailing[0];
          if (const auto found = type_symbols_.find(name); found != type_symbols_.end()) {
            for (const TypeSymbol& symbol : found->second) {
              if (symbol.unit != qualified->unit) continue;
              if (symbol.visibility == ast::Visibility::Private) continue;
              element = symbol.type;
              break;
            }
          }
          if (!element.has_value()) {
            if (const auto alias = aliases_.find(std::string(interner_.view(name)));
                alias != aliases_.end()) {
              for (const AliasSymbol& symbol : alias->second) {
                if (symbol.unit != qualified->unit) continue;
                if (symbol.visibility == ast::Visibility::Private) continue;
                element = expand_alias(symbol, {}, {}, base->span);
                break;
              }
            }
          }
        }
      }
      if (element.has_value() && types_.valid(*element)) {
        TypeId array_type = *element;
        for (std::size_t i = lengths.size(); i-- > 0;) {
          array_type = types_.array_of(array_type, lengths[i]);
        }
        return array_type;
      }
    }
  }
  return infer_expr_type(expr);
}

std::optional<TypeId> HirBuilder::named_builtin_type(std::string_view name) {
  if (name == "IndexException") return types_.index_exception_type();
  if (name == "KeyException") return types_.key_exception_type();
  if (name == "NullReferenceException") return types_.null_reference_exception_type();
  if (name == "TypeCastException") return types_.type_cast_exception_type();
  if (name == "BorrowConflictException") return types_.borrow_conflict_exception_type();
  if (name == "InvalidOperationException") return types_.invalid_operation_exception_type();
  if (name == "ArithmeticException") return types_.arithmetic_exception_type();
  if (name == "OutOfMemoryException") return types_.out_of_memory_exception_type();
  if (name == "ThreadStartException") return types_.thread_start_exception_type();
  if (name == "StackOverflowException") return types_.stack_overflow_exception_type();
  if (name == "Exception") return types_.exception_interface_type();
  return types_.builtin_from(name);
}

std::optional<TypeId> HirBuilder::peek_type(std::string_view name) {
  if (const auto type = comptime_enum_type(name); type.has_value()) return type;
  // `String` is the prelude type; a user declaration may not shadow it.
  if (name == "String" && string_type_.valid()) return string_type_;
  if (const auto builtin = named_builtin_type(name); builtin.has_value()) return builtin;
  const auto found = type_symbols_.find(interner_.intern(name));
  if (found != type_symbols_.end()) {
    std::optional<TypeId> result;
    for (const TypeSymbol& symbol : found->second) {
      // A type reached through a used unit's public signature is visible too (S15.4.R02),
      // so `Enum.Variant` works right after `use` of the unit that names the enum.
      if (!can_see(symbol.unit, symbol.visibility) &&
          !closure_visible(current_unit_, symbol.unit, name)) {
        continue;
      }
      if (symbol.unit == current_unit_) return symbol.type;
      if (result.has_value()) return std::nullopt;  // ambiguous
      result = symbol.type;
    }
    if (result.has_value()) return result;
  }
  if (const auto alias = aliases_.find(std::string(name)); alias != aliases_.end()) {
    const AliasSymbol* chosen = nullptr;
    for (const AliasSymbol& symbol : alias->second) {
      if ((!can_see(symbol.unit, symbol.visibility) &&
           !closure_visible(current_unit_, symbol.unit, name)) ||
          symbol.declaration == nullptr || !symbol.declaration->type_params.empty()) {
        continue;
      }
      if (symbol.unit == current_unit_) {
        chosen = &symbol;
        break;
      }
      if (chosen != nullptr) return std::nullopt;  // ambiguous
      chosen = &symbol;
    }
    if (chosen != nullptr) {
      const TypeId expanded = expand_alias(*chosen, {}, {}, Span{});
      if (!types_.is_error(expanded)) return expanded;
    }
  }
  return std::nullopt;
}

std::optional<TypeId> HirBuilder::find_type(std::string_view name, Span span) {
  if (const auto type = comptime_enum_type(name); type.has_value()) return type;
  if (name == "String" && string_type_.valid()) return string_type_;
  const auto found = type_symbols_.find(interner_.intern(name));
  if (found != type_symbols_.end()) {
    std::optional<TypeId> result;
    for (const TypeSymbol& symbol : found->second) {
      if (!can_see(symbol.unit, symbol.visibility) &&
          !closure_visible(current_unit_, symbol.unit, name)) {
        continue;
      }
      if (symbol.unit == current_unit_) return symbol.type;
      if (result.has_value()) {
        error(span, DiagId::SemaAmbiguous, "ambiguous type name '" + std::string(name) + "'");
        return std::nullopt;
      }
      result = symbol.type;
    }
    if (result.has_value()) return result;
  }
  const std::string key = std::to_string(span.file.value()) + ":" +
                          std::to_string(span.begin) + ":" + std::string(name);
  if (reported_unknown_types_.insert(key).second) {
    error(span, DiagId::SemaUnknownType, "unknown type '" + std::string(name) + "'");
  }
  return std::nullopt;
}

std::optional<FuncId> HirBuilder::string_static_method(std::string_view name) {
  if (!string_type_.valid()) return std::nullopt;
  const auto found =
      static_method_ids_.find(method_key(string_type_, interner_.intern(name)));
  if (found == static_method_ids_.end()) return std::nullopt;
  return found->second;
}

void HirBuilder::resolve_string_contract() {
  if (string_contract_resolved_) return;
  string_contract_resolved_ = true;
  if (!string_type_.valid()) return;
  string_factory_ = string_static_method("__from_static").value_or(FuncId{});
  string_format_int_ = string_static_method("__format_int").value_or(FuncId{});
  string_format_uint_ = string_static_method("__format_uint").value_or(FuncId{});
  string_format_float_ = string_static_method("__format_float").value_or(FuncId{});
  string_format_float32_ = string_static_method("__format_float32").value_or(FuncId{});
  string_pad_ = string_static_method("__pad").value_or(FuncId{});
  string_from_cstr_ = string_static_method("__from_cstr").value_or(FuncId{});
  const auto check = [&](FuncId id, std::string_view name,
                         const std::vector<TypeId>& expected) {
    if (!id.valid()) {
      error(string_decl_span_, DiagId::SemaUnknownName,
            "the prelude 'String' must declare '" + std::string(name) + "'");
      return;
    }
    const hir::HirFunction& function = unit_.function(id);
    bool matches = function.params.size() == expected.size() &&
                   types_.unqualified(function.return_type) == string_type_;
    for (std::size_t i = 0; matches && i < expected.size(); ++i) {
      matches = types_.const_compatible(
          function.locals[function.params[i].value()].type, expected[i]);
    }
    if (!matches) {
      error(string_decl_span_, DiagId::SemaTypeMismatch,
            "the prelude 'String." + std::string(name) +
                "' has an incompatible signature");
    }
  };
  const TypeId character = types_.char_type();
  const TypeId byte_pointer = types_.pointer_to(character);
  const TypeId isize = types_.isize_type();
  const TypeId integer = types_.int_type();
  const TypeId boolean = types_.bool_type();
  check(string_factory_, "__from_static", {byte_pointer, isize});
  check(string_format_int_, "__format_int",
        {types_.long_type(), integer, boolean, isize, boolean, boolean});
  check(string_format_uint_, "__format_uint",
        {types_.ulong_type(), integer, boolean, isize, boolean, boolean});
  check(string_format_float_, "__format_float",
        {types_.double_type(), character, integer, isize, boolean, boolean});
  check(string_format_float32_, "__format_float32",
        {types_.double_type(), character, integer, isize, boolean, boolean});
  check(string_pad_, "__pad", {string_type_, isize, character, integer});
}

HirExprId HirBuilder::build_string_literal(std::string_view bytes, Span span) {
  if (!string_type_.valid()) {
    error(span, DiagId::SemaUnknownType,
          "a string literal requires the prelude type 'String'");
    return make_error(span);
  }
  resolve_string_contract();
  if (!string_factory_.valid() || string_factory_.value() >= unit_.function_count()) {
    return make_error(span);
  }
  return unit_.add_expr(
      string_type_, span,
      hir::HirStringLiteral{interner_.intern(bytes), string_factory_});
}

std::optional<HirBuilder::ManifestConstant> HirBuilder::find_manifest(InternedString name,
                                                                     Span span,
                                                                     bool report_ambiguous) {
  const auto found = manifest_symbols_.find(name);
  if (found == manifest_symbols_.end()) return comptime_constant(name);
  std::optional<ManifestConstant> result;
  for (const ManifestSymbol& symbol : found->second) {
    if (!can_see(symbol.unit, symbol.visibility)) continue;
    if (result.has_value()) {
      if (report_ambiguous) {
        error(span, DiagId::SemaAmbiguous,
              "ambiguous unit-level constant '" + std::string(interner_.view(name)) + "'");
      }
      return std::nullopt;
    }
    result = symbol.constant;
  }
  if (result.has_value()) return result;
  return comptime_constant(name);
}

std::optional<HirBuilder::ManifestConstant> HirBuilder::find_manifest_in_unit(
    std::uint32_t unit, InternedString name) {
  const auto found = manifest_symbols_.find(name);
  if (found == manifest_symbols_.end()) return std::nullopt;
  for (const ManifestSymbol& symbol : found->second) {
    if (symbol.unit != unit) continue;
    if (!can_see(symbol.unit, symbol.visibility)) continue;
    return symbol.constant;
  }
  return std::nullopt;
}

std::optional<HirBuilder::ManifestConstant> HirBuilder::eval_manifest(
    const ast::Expr& expr) {
  const auto manifest_to_const = [&](const ManifestConstant& constant) -> ConstValue {
    if (constant.kind == ManifestConstant::Kind::Float) {
      return ConstValue{ConstValue::Kind::Float, 0, constant.floating};
    }
    if (constant.kind == ManifestConstant::Kind::Bool) {
      return ConstValue{ConstValue::Kind::Bool, constant.integer, 0.0};
    }
    int bits = constant.bits;
    bool is_unsigned = constant.is_unsigned;
    if (constant.type.valid() && types_.is_integer(constant.type)) {
      bits = static_cast<int>(types_.info(constant.type).bits);
      is_unsigned = !types_.is_signed_integer(constant.type);
    } else if (constant.type.valid() && types_.is_enum(constant.type)) {
      bits = static_cast<int>(types_.info(constant.type).bits);
      is_unsigned = !types_.is_signed_enum(constant.type);
    }
    return ConstValue{ConstValue::Kind::Integer, constant.integer, 0.0, bits, is_unsigned};
  };
  const auto enum_variant_constant = [&](TypeId enum_type, std::string_view variant_name)
      -> std::optional<ManifestConstant> {
    const TypeId base = types_.unqualified(enum_type);
    for (auto scope = active_enum_scopes_.rbegin(); scope != active_enum_scopes_.rend();
         ++scope) {
      if (scope->first != base) continue;
      const auto found = scope->second.find(std::string(variant_name));
      if (found == scope->second.end()) return std::nullopt;
      ManifestConstant constant;
      constant.type = base;
      constant.kind = ManifestConstant::Kind::Integer;
      constant.integer = found->second;
      constant.bits = static_cast<int>(types_.info(types_.enum_underlying(base)).bits);
      constant.is_unsigned = !types_.is_signed_enum(base);
      return constant;
    }
    return std::nullopt;
  };
  const auto resolve_field_constant = [&](const ast::FieldExpr& field)
      -> std::optional<ManifestConstant> {
    if (field.base != nullptr && field.base->kind == ast::NodeKind::Identifier) {
      const auto& base = static_cast<const ast::IdentifierExpr&>(*field.base);
      const auto type = peek_type(interner_.view(base.name));
      if (type.has_value() && types_.is_enum(*type)) {
        if (const auto active =
                enum_variant_constant(*type, interner_.view(field.field));
            active.has_value()) {
          return active;
        }
        if (resolving_enums_.contains(types_.unqualified(*type).value())) {
          return std::nullopt;
        }
        ensure_enum_variants(*type);
        for (const EnumVariant& variant : types_.info(*type).variants) {
          if (variant.name != interner_.view(field.field)) continue;
          ManifestConstant constant;
          constant.type = *type;
          constant.kind = ManifestConstant::Kind::Integer;
          constant.integer = static_cast<std::int64_t>(variant.value);
          constant.bits = static_cast<int>(types_.info(types_.enum_underlying(*type)).bits);
          constant.is_unsigned = !types_.is_signed_enum(*type);
          return constant;
        }
      }
    }
    if (const auto qualified = split_qualified_name(field, field.span);
        qualified.has_value() && qualified->trailing.size() == 1) {
      return find_manifest_in_unit(qualified->unit, qualified->trailing[0]);
    }
    return std::nullopt;
  };
  if (expr.kind == ast::NodeKind::Call) {
    if (auto define = eval_define_call(static_cast<const ast::CallExpr&>(expr));
        define.has_value()) {
      return define;
    }
  }
  if (expr.kind == ast::NodeKind::Identifier) {
    const auto& identifier = static_cast<const ast::IdentifierExpr&>(expr);
    for (auto scope = active_enum_scopes_.rbegin(); scope != active_enum_scopes_.rend();
         ++scope) {
      if (const auto active = enum_variant_constant(scope->first, interner_.view(identifier.name));
          active.has_value()) {
        return active;
      }
    }
    if (const auto bound = value_bindings_.find(identifier.name);
        bound != value_bindings_.end()) {
      ManifestConstant constant;
      constant.kind = ManifestConstant::Kind::Integer;
      constant.integer = bound->second;
      constant.bits = static_cast<int>(types_.info(types_.isize_type()).bits);
      constant.is_unsigned = false;
      return constant;
    }
    if (const auto found = find_manifest(identifier.name, expr.span);
        found.has_value()) {
      return found;
    }
    // Function declarations are lowered after unit constants, so record the initializer and
    // resolve the function value at use time.
    for (const ast::Program* program : programs_) {
      for (const ast::FuncDecl* function : program->functions) {
        if (function->name != identifier.name) continue;
        ManifestConstant constant;
        constant.kind = ManifestConstant::Kind::Function;
        constant.literal = &expr;
        return constant;
      }
    }
    return std::nullopt;
  }
  if (expr.kind == ast::NodeKind::SizeofType) {
    const auto& size = static_cast<const ast::SizeofTypeExpr&>(expr);
    if (size.type == nullptr) return std::nullopt;
    const TypeId type = lower_type(*size.type);
    if (types_.is_error(type)) return std::nullopt;
    if (types_.is_void(type)) {
      if (!manifest_error_reported_) {
        manifest_error_reported_ = true;
        error(expr.span, DiagId::SemaVoidValue,
              std::string("'") + (size.is_alignof ? "alignof" : "sizeof") +
                  "(void)' is not allowed");
      }
      return std::nullopt;
    }
    ManifestConstant constant;
    constant.kind = ManifestConstant::Kind::Integer;
    constant.integer = size.is_alignof
                           ? types_.info(type).align
                           : static_cast<std::int64_t>((types_.info(type).bits + 7) / 8);
    constant.bits = static_cast<int>(types_.info(types_.isize_type()).bits);
    return constant;
  }
  if (expr.kind == ast::NodeKind::SizeofExpr) {
    const auto& size = static_cast<const ast::SizeofExpr&>(expr);
    if (size.operand == nullptr) return std::nullopt;
    const auto type = sizeof_operand_type(*size.operand);
    if (!type.has_value()) {
      if (!manifest_error_reported_) {
        manifest_error_reported_ = true;
        error(expr.span, DiagId::SemaUnknownType,
              "cannot determine the type of the '" +
                  std::string(size.is_alignof ? "alignof" : "sizeof") + "' operand");
      }
      return std::nullopt;
    }
    if (types_.is_error(*type)) return std::nullopt;
    if (types_.is_void(*type)) {
      if (!manifest_error_reported_) {
        manifest_error_reported_ = true;
        error(expr.span, DiagId::SemaVoidValue,
              std::string("'") + (size.is_alignof ? "alignof" : "sizeof") +
                  "(void)' is not allowed");
      }
      return std::nullopt;
    }
    ManifestConstant constant;
    constant.type = types_.isize_type();
    constant.kind = ManifestConstant::Kind::Integer;
    constant.integer = size.is_alignof
                           ? types_.info(*type).align
                           : static_cast<std::int64_t>((types_.info(*type).bits + 7) / 8);
    constant.bits = static_cast<int>(types_.info(types_.isize_type()).bits);
    constant.is_unsigned = false;
    return constant;
  }
  if (expr.kind == ast::NodeKind::Offsetof) {
    const auto& offset = static_cast<const ast::OffsetofExpr&>(expr);
    if (offset.type == nullptr) return std::nullopt;
    const TypeId type = lower_type(*offset.type);
    if (types_.is_error(type)) return std::nullopt;
    if (!types_.is_struct(type) && !types_.is_union(type)) {
      if (!manifest_error_reported_) {
        manifest_error_reported_ = true;
        error(expr.span, DiagId::SemaTypeMismatch,
              "'offsetof' requires a struct or union type");
      }
      return std::nullopt;
    }
    for (const StructField& field : types_.info(type).fields) {
      if (field.name != interner_.view(offset.field)) continue;
      ManifestConstant constant;
      constant.kind = ManifestConstant::Kind::Integer;
      constant.integer = field.offset;
      constant.bits = static_cast<int>(types_.info(types_.isize_type()).bits);
      return constant;
    }
    if (const auto promoted = find_promoted_field(type, interner_.view(offset.field));
        promoted.has_value()) {
      if (const auto value = promoted_field_offset(type, *promoted); value.has_value()) {
        ManifestConstant constant;
        constant.kind = ManifestConstant::Kind::Integer;
        constant.integer = static_cast<std::int64_t>(*value);
        constant.bits = static_cast<int>(types_.info(types_.isize_type()).bits);
        return constant;
      }
    }
    if (!manifest_error_reported_) {
      manifest_error_reported_ = true;
      error(expr.span, DiagId::SemaUnknownName,
            "struct '" + std::string(types_.name(type)) + "' has no field '" +
                std::string(interner_.view(offset.field)) + "'");
    }
    return std::nullopt;
  }
  if (expr.kind == ast::NodeKind::Field) {
    return resolve_field_constant(static_cast<const ast::FieldExpr&>(expr));
  }
  if (expr.kind == ast::NodeKind::NullLiteral) {
    ManifestConstant constant;
    constant.kind = ManifestConstant::Kind::Null;
    return constant;
  }
  if (expr.kind == ast::NodeKind::StringLiteral) {
    ManifestConstant constant;
    constant.kind = ManifestConstant::Kind::String;
    constant.literal = &expr;
    return constant;
  }
  const auto value = eval_const_expression(
      expr, [&](InternedString name) -> std::optional<ConstValue> {
        if (const auto bound = value_bindings_.find(name); bound != value_bindings_.end()) {
          // Generic value parameters are `isize` constants.
          return ConstValue{ConstValue::Kind::Integer, bound->second, 0.0,
                            static_cast<int>(types_.info(types_.isize_type()).bits), false};
        }
        for (auto scope = active_enum_scopes_.rbegin();
             scope != active_enum_scopes_.rend(); ++scope) {
          const auto active = scope->second.find(std::string(interner_.view(name)));
          if (active == scope->second.end()) continue;
          const TypeId underlying = types_.enum_underlying(scope->first);
          return ConstValue{ConstValue::Kind::Integer, active->second, 0.0,
                            static_cast<int>(types_.info(underlying).bits),
                            !types_.is_signed_integer(underlying)};
        }
        const auto found = find_manifest(name, expr.span);
        if (!found.has_value()) return std::nullopt;
        return manifest_to_const(*found);
      },
      [&](const ast::Expr& at, std::string_view message) {
        if (manifest_error_reported_) return;
        manifest_error_reported_ = true;
        error(at.span, DiagId::SemaInvalidOperand, std::string(message));
      },
      [&](const ast::CastExpr& cast_expr,
          const ConstValue& input) -> std::optional<ConstValue> {
        if (cast_expr.type == nullptr) return std::nullopt;
        const TypeId target = lower_type(*cast_expr.type);
        if (types_.is_error(target)) return std::nullopt;
        const auto fail = [&](const char* message) -> std::optional<ConstValue> {
          if (!manifest_error_reported_) {
            manifest_error_reported_ = true;
            error(cast_expr.span, DiagId::SemaLiteralRange, message);
          }
          return std::nullopt;
        };
        if (types_.is_integer(target) || types_.is_enum(target)) {
          const TypeId check_type = types_.is_enum(target)
                                        ? types_.enum_underlying(target)
                                        : target;
          const std::uint64_t bits = types_.info(check_type).bits;
          const bool signed_type = types_.is_signed_integer(check_type);
          if (input.kind == ConstValue::Kind::Integer) {
            // Integer-to-integer casts wrap like the runtime conversion (only the low
            // `bits` participate): there is no range error for an integer operand, so
            // e.g. `(18446744073709551615ul) as ulong` keeps its full 64-bit value.
            const std::int64_t wrapped =
                int_ops::wrap_integer(input.integer, static_cast<int>(bits), !signed_type);
            return ConstValue{ConstValue::Kind::Integer, wrapped, 0.0,
                              static_cast<int>(bits), !signed_type};
          }
          if (input.kind != ConstValue::Kind::Float) {
            return fail("constant conversion requires a numeric value");
          }
          if (!std::isfinite(input.floating)) {
            return fail("constant conversion requires a finite value");
          }
          const double truncated = std::trunc(input.floating);
          // The exact half-open bound: INT64_MAX rounds to 2^63 as a double, so
          // testing `> 2^63` would let 2^63 through to an undefined cast.
          const double upper = 9223372036854775808.0;  // 2^63
          if (truncated < -upper || truncated >= upper) {
            return fail("constant does not fit the target type");
          }
          const std::int64_t result = static_cast<std::int64_t>(truncated);
          bool fits = true;
          if (bits < 64) {
            if (signed_type) {
              const std::int64_t low = -(std::int64_t{1} << (bits - 1));
              const std::int64_t high = (std::int64_t{1} << (bits - 1)) - 1;
              fits = result >= low && result <= high;
            } else {
              const std::uint64_t high = (std::uint64_t{1} << bits) - 1;
              fits = result >= 0 &&
                     static_cast<std::uint64_t>(result) <= high;
            }
          } else if (!signed_type) {
            fits = result >= 0;
          }
          if (!fits) return fail("constant does not fit the target type");
          return ConstValue{ConstValue::Kind::Integer, result, 0.0,
                            static_cast<int>(bits), !signed_type};
        }
        if (types_.is_float(target)) {
          if (input.kind == ConstValue::Kind::Float) {
            double result = input.floating;
            if (types_.info(target).bits == 32) {
              result = static_cast<double>(static_cast<float>(result));
            }
            return ConstValue{ConstValue::Kind::Float, 0, result};
          }
          if (input.kind == ConstValue::Kind::Integer) {
            return ConstValue{ConstValue::Kind::Float, 0,
                              static_cast<double>(input.integer)};
          }
          return fail("constant conversion requires a numeric value");
        }
        return std::nullopt;
      },
      [&](const ast::Expr& at) -> std::optional<ConstValue> {
        const auto constant = eval_manifest(at);
        if (!constant.has_value() || constant->kind != ManifestConstant::Kind::Integer) {
          return std::nullopt;
        }
        return ConstValue{ConstValue::Kind::Integer, constant->integer, 0.0,
                          constant->bits, constant->is_unsigned};
      },
      [&](const ast::Expr& at) -> std::optional<ConstValue> {
        if (at.kind != ast::NodeKind::Field) return std::nullopt;
        const auto constant =
            resolve_field_constant(static_cast<const ast::FieldExpr&>(at));
        if (!constant.has_value() || constant->kind != ManifestConstant::Kind::Integer) {
          return std::nullopt;
        }
        return manifest_to_const(*constant);
      });
  if (!value.has_value()) return std::nullopt;
  ManifestConstant constant;
  switch (value->kind) {
    case ConstValue::Kind::Integer:
      constant.kind = ManifestConstant::Kind::Integer;
      constant.integer = value->integer;
      constant.bits = value->bits;
      constant.is_unsigned = value->is_unsigned;
      break;
    case ConstValue::Kind::Float:
      constant.kind = ManifestConstant::Kind::Float;
      constant.floating = value->floating;
      break;
    case ConstValue::Kind::Bool:
      constant.kind = ManifestConstant::Kind::Bool;
      constant.integer = value->integer;
      break;
    default: return std::nullopt;
  }
  return constant;
}

HirExprId HirBuilder::build_manifest_value(const ManifestConstant& value, Span span) {
  if (value.kind == ManifestConstant::Kind::Function) {
    return build_expr(*value.literal, value.type);
  }
  if (value.kind == ManifestConstant::Kind::String && value.literal != nullptr) {
    return build_expr(*value.literal, value.type);
  }
  if (value.kind == ManifestConstant::Kind::Null) {
    return unit_.add_expr(value.type, span, hir::HirNullLiteral{});
  }
  // Integer literals carry the two's-complement bit pattern of their expression type.
  // Manifest values are stored as signed 64-bit mathematical values, so a negative
  // `int` must be masked to 32 bits before comparison/folding (otherwise -1 becomes
  // 0xFFFFFFFFFFFFFFFF and `EOF == -1` is false).
  const auto literal_bits = [&](TypeId type) -> std::uint64_t {
    const std::uint64_t bits = types_.info(type).bits;
    if (bits == 0 || bits > 64) return static_cast<std::uint64_t>(value.integer);
    return int_ops::as_unsigned_bits(value.integer, static_cast<int>(bits));
  };
  if (types_.is_enum(value.type)) {
    return unit_.add_expr(value.type, span,
                          hir::HirIntLiteral{literal_bits(value.type)});
  }
  if (types_.is_bool(value.type)) {
    return unit_.add_expr(value.type, span,
                          hir::HirBoolLiteral{value.integer != 0});
  }
  if (types_.is_integer(value.type)) {
    return unit_.add_expr(value.type, span,
                          hir::HirIntLiteral{literal_bits(value.type)});
  }
  return unit_.add_expr(value.type, span, hir::HirFloatLiteral{value.floating});
}
}  // namespace muc
