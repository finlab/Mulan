// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      typed formatting lowering (`std.fmt` / f-string / IFormattable)
// not:       general expression lowering or string literal decoding
// pass:      sema → hir
// concept:   formatting

#include "hir/hir_builder.hpp"
#include "hir/builder/detail.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "base/string_interner.hpp"
#include "hir/hir_references.hpp"
#include "load/unit_loader.hpp"

namespace muc {

using namespace hir_detail;

namespace {

void refresh_index_reads(hir::HirUnit& unit, hir::HirPlace& place, Span span) {
  for (hir::HirProjection& projection : place.projections) {
    if ((projection.kind == hir::HirProjection::Kind::Index ||
         projection.kind == hir::HirProjection::Kind::PtrIndex) &&
        projection.index.valid()) {
      if (const auto* index =
              std::get_if<hir::HirPlaceRead>(&unit.expr(projection.index).data)) {
        const TypeId type = unit.expr(projection.index).type;
        projection.index = unit.add_expr(type, span, hir::HirPlaceRead{index->place});
      }
    }
  }
}

}  // namespace

HirExprId HirBuilder::call_string_helper(FuncId callee, Span span,
                                         std::vector<HirExprId> args) {
  if (!callee.valid() || callee.value() >= unit_.function_count()) {
    return make_error(span);
  }
  const hir::HirFunction& function = unit_.function(callee);
  for (std::size_t i = 0; i < args.size() && i < function.params.size(); ++i) {
    const TypeId target = function.locals[function.params[i].value()].type;
    if (unit_.expr(args[i]).type == target) continue;
    if (!convert_to(args[i], target)) {
      args[i] = unit_.add_expr(target, span, hir::HirCast{args[i]});
    }
  }
  note_call_arguments(callee, 0, args, span);
  return unit_.add_expr(function.return_type, span,
                        hir::HirCall{callee, std::move(args)});
}

HirExprId HirBuilder::build_builtin_to_string(HirExprId value, Span span) {
  if (!value.valid()) return make_error(span);
  resolve_string_contract();
  TypeId raw_type = unit_.expr(value).type;
  const TypeId type = types_.unqualified(raw_type);
  if (types_.is_error(type)) return value;
  if (raw_type != type) {
    HirExprId converted = value;
    if (convert_to(converted, type)) {
      value = converted;
      raw_type = type;
    }
  }
  if (is_string_type(type)) {
    if (raw_type != string_type_) {
      if (!convert_to(value, string_type_)) return make_error(span);
    }
    return value;
  }
  if (types_.is_bool(type)) {
    const HirExprId yes = build_string_literal("true", span);
    const HirExprId no = build_string_literal("false", span);
    return unit_.add_expr(string_type_, span, hir::HirConditional{value, yes, no});
  }
  if (types_.is_enum(type)) {
    return build_enum_to_string(value, type, span);
  }
  if (types_.is_variant(type)) {
    return build_variant_to_string(value, type, span);
  }
  if (types_.is_dynamic_array(type) || types_.kind(type) == TypeKind::Array) {
    return build_array_to_string(value, type, span);
  }
  if (types_.is_pointer(type)) {
    return build_pointer_to_string(value, type, span);
  }
  if (types_.is_integer(type)) {
    const TypeId format_type =
        type;
    HirExprId formatted = value;
    const bool signed_value = types_.is_signed_integer(format_type);
    const FuncId helper = signed_value ? string_format_int_ : string_format_uint_;
    return call_string_helper(
        helper, span,
        {formatted,
         unit_.add_expr(types_.int_type(), span, hir::HirIntLiteral{10}),
         unit_.add_expr(types_.bool_type(), span, hir::HirBoolLiteral{false}),
         unit_.add_expr(types_.isize_type(), span, hir::HirIntLiteral{0}),
         unit_.add_expr(types_.bool_type(), span, hir::HirBoolLiteral{false}),
         unit_.add_expr(types_.bool_type(), span, hir::HirBoolLiteral{false})});
  }
  if (types_.is_float(type)) {
    const bool single = types_.unqualified(type) == types_.float_type();
    return call_string_helper(
        single ? string_format_float32_ : string_format_float_, span,
        {value,
         unit_.add_expr(types_.char_type(), span, hir::HirCharLiteral{'g'}),
         unit_.add_expr(types_.int_type(), span,
                        hir::HirIntLiteral{static_cast<std::uint64_t>(-1)}),
         unit_.add_expr(types_.isize_type(), span, hir::HirIntLiteral{0}),
         unit_.add_expr(types_.bool_type(), span, hir::HirBoolLiteral{false}),
         unit_.add_expr(types_.bool_type(), span, hir::HirBoolLiteral{false})});
  }
  error(span, DiagId::SemaUnsupported,
        "type '" + type_name(type) + "' has no builtin string formatting");
  return make_error(span);
}

HirExprId HirBuilder::build_enum_to_string(HirExprId value, TypeId enum_type, Span span) {
  const TypeId base = types_.unqualified(enum_type);
  const TypeId underlying = types_.enum_underlying(base);
  HirExprId input = value;
  hir::HirPlace place{};
  bool have_place = false;
  if (is_place_value(value)) {
    HirExprId source = value;
    if (const auto resolved = value_reference_place(value, span, &source);
        resolved.has_value()) {
      place = *resolved;
      have_place = true;
    }
  }
  if (!have_place) {
    const LocalId temp = add_local(
        interner_.intern("$fmt_enum" + std::to_string(match_counter_++)), base, false,
        false, span, false);
    merge_origins(temp, expr_origins(value));
    pending_stmts_.push_back(unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{temp, {}}, input}));
    place = hir::HirPlace{temp, {}};
  }
  bool first_read = true;
  bool place_index_used = false;
  const auto take_place = [&]() {
    hir::HirPlace fresh = place;
    if (place_index_used) {
      refresh_index_reads(unit_, fresh, span);
    } else {
      place_index_used = true;
    }
    return fresh;
  };
  const auto read_underlying = [&]() -> HirExprId {
    HirExprId read = input;
    if (!first_read || !have_place) {
      const hir::HirPlace fresh = take_place();
      read = unit_.add_expr(base, span, hir::HirPlaceRead{fresh});
    }
    first_read = false;
    return unit_.add_expr(underlying, span, hir::HirCast{read});
  };
  // Unknown underlying values keep the old decimal representation so every enum value
  // remains displayable. Declared aliases choose the first name with that value.
  HirExprId result = build_builtin_to_string(read_underlying(), span);
  const auto& variants = types_.info(base).variants;
  for (auto variant = variants.rbegin(); variant != variants.rend(); ++variant) {
    const HirExprId candidate =
        unit_.add_expr(underlying, span,
                       hir::HirIntLiteral{static_cast<std::uint64_t>(variant->value)});
    const HirExprId condition = unit_.add_expr(
        types_.bool_type(), span,
        hir::HirBinary{BinaryOp::Equal, read_underlying(), candidate});
    const HirExprId name = build_string_literal(variant->name, span);
    result = unit_.add_expr(string_type_, span,
                            hir::HirConditional{condition, name, result});
  }
  return result;
}

HirExprId HirBuilder::build_variant_to_string(HirExprId value, TypeId variant_type,
                                              Span span) {
  const TypeId base = types_.unqualified(variant_type);
  HirExprId input = value;
  hir::HirPlace place{};
  bool have_place = false;
  if (is_place_value(value) &&
      std::holds_alternative<hir::HirPlaceRead>(unit_.expr(value).data)) {
    HirExprId source = value;
    if (const auto resolved = value_reference_place(value, span, &source);
        resolved.has_value()) {
      place = *resolved;
      have_place = true;
    }
  }
  if (!have_place) {
    const LocalId temp = add_local(
        interner_.intern("$fmt_variant" + std::to_string(match_counter_++)), base, false,
        false, span, false);
    merge_origins(temp, expr_origins(value));
    pending_stmts_.push_back(unit_.add_stmt(
        span, hir::HirAssign{hir::HirPlace{temp, {}}, input}));
    place = hir::HirPlace{temp, {}};
  }
  bool first_read = true;
  bool place_index_used = false;
  const auto take_place = [&]() {
    hir::HirPlace fresh = place;
    if (place_index_used) {
      refresh_index_reads(unit_, fresh, span);
    } else {
      place_index_used = true;
    }
    return fresh;
  };
  const auto read_tag = [&]() -> HirExprId {
    if (first_read && have_place) {
      first_read = false;
      // Consume the original place-read node for the first tag test so the source
      // expression is not left orphaned; later tests use fresh reads from the same place.
      if (auto* read = std::get_if<hir::HirPlaceRead>(&unit_.expr(input).data)) {
        read->place.projections.push_back(
            hir::HirProjection{hir::HirProjection::Kind::VariantTag, HirExprId{}, 0, 0});
        unit_.expr(input).type = types_.int_type();
        return input;
      }
    }
    first_read = false;
    hir::HirPlace tag_place = take_place();
    tag_place.projections.push_back(
        hir::HirProjection{hir::HirProjection::Kind::VariantTag, HirExprId{}, 0, 0});
    return unit_.add_expr(types_.int_type(), span, hir::HirPlaceRead{tag_place});
  };
  const auto concat = [&](HirExprId left, HirExprId right) -> HirExprId {
    const auto combined =
        build_static_binary(std::nullopt, left, std::nullopt, right, BinaryOp::Add, span);
    if (!combined.has_value()) return make_error(span);
    return *combined;
  };
  const auto read_payload = [&](std::uint32_t alt, std::uint32_t index,
                                TypeId payload_type) -> HirExprId {
    hir::HirPlace payload_place = take_place();
    payload_place.projections.push_back(hir::HirProjection{
        hir::HirProjection::Kind::VariantPayload, HirExprId{}, alt, index});
    return unit_.add_expr(payload_type, span, hir::HirPlaceRead{payload_place});
  };
  const auto& alternatives = types_.info(base).alternatives;
  HirExprId result = build_string_literal("<invalid>", span);
  for (std::uint32_t alt = static_cast<std::uint32_t>(alternatives.size());
       alt-- > 0;) {
    const VariantAlt& alternative = alternatives[alt];
    const HirExprId tag_value = unit_.add_expr(
        types_.int_type(), span, hir::HirIntLiteral{static_cast<std::uint64_t>(alt)});
    const HirExprId condition = unit_.add_expr(
        types_.bool_type(), span, hir::HirBinary{BinaryOp::Equal, read_tag(), tag_value});
    std::string display = type_name(base) + "." + alternative.name;
    if (!alternative.payload.empty()) {
      std::string opening = display + "(";
      HirExprId text = build_string_literal(opening, span);
      for (std::size_t i = 0; i < alternative.payload.size(); ++i) {
        if (i > 0) {
          text = concat(text, build_string_literal(", ", span));
        }
        const TypeId payload_type = alternative.payload[i];
        const HirExprId payload = read_payload(
            alt, static_cast<std::uint32_t>(i), payload_type);
        const HirExprId payload_text =
            build_formattable_to_string(payload, payload_type, span);
        if (types_.is_error(unit_.expr(payload_text).type)) return make_error(span);
        text = concat(text, payload_text);
      }
      text = concat(text, build_string_literal(")", span));
      result = unit_.add_expr(string_type_, span, hir::HirConditional{condition, text, result});
    } else {
      const HirExprId text = build_string_literal(display, span);
      result = unit_.add_expr(string_type_, span, hir::HirConditional{condition, text, result});
    }
  }
  return result;
}

HirExprId HirBuilder::build_array_to_string(HirExprId value, TypeId array_type, Span span) {
  const TypeId base = types_.unqualified(array_type);
  const bool dynamic = types_.is_dynamic_array(base);
  const TypeId element = types_.info(base).element;
  const TypeId pointer_type = types_.pointer_to(base);
  const auto add_expr = [&](TypeId type, hir::HirExprData data) {
    return unit_.add_expr(type, span, std::move(data));
  };
  const auto add_stmt = [&](hir::HirStmtData data) {
    return unit_.add_stmt(span, std::move(data));
  };
  // Array values have no nominal type to attach a library extension to. The formatter is
  // still stdlib-driven for the element text; this compiler-owned loop only handles the
  // array shape. Build a helper lazily per concrete array type so nested arrays call a
  // normal function instead of hoisting an inner loop out of the outer loop.
  FuncId helper{};
  if (const auto found = array_formatter_helpers_.find(base.value());
      found != array_formatter_helpers_.end()) {
    helper = found->second;
  } else {
    const FuncId saved_function = current_func_id_;
    std::vector<HirStmtId> saved_pending;
    saved_pending.swap(pending_stmts_);
    hir::HirFunction function;
    function.name = interner_.intern("$fmt_array_" + std::to_string(base.value()));
    function.return_type = string_type_;
    const LocalId array_local{0};
    const LocalId result_local{1};
    const LocalId length_local{2};
    const LocalId index_local{3};
    function.params.push_back(array_local);
    function.locals.push_back({interner_.intern("array"), pointer_type, true, false, span, false});
    function.locals.push_back(
        {interner_.intern("result"), string_type_, false, false, span, false});
    function.locals.push_back({interner_.intern("length"), types_.isize_type(), false, false, span, false});
    function.locals.push_back({interner_.intern("index"), types_.isize_type(), false, false, span, false});
    helper = unit_.add_function(std::move(function));
    array_formatter_helpers_[base.value()] = helper;
    current_func_id_ = helper;
    current_ = &unit_.function(helper);
    const auto isize_local_read = [&](LocalId local) -> HirExprId {
      return add_expr(types_.isize_type(), hir::HirPlaceRead{hir::HirPlace{local, {}}});
    };
    const auto result_read = [&]() -> HirExprId {
      return add_expr(string_type_, hir::HirPlaceRead{hir::HirPlace{result_local, {}}});
    };
    const auto array_read = [&]() -> HirExprId {
      hir::HirProjection deref{
          hir::HirProjection::Kind::Deref, HirExprId{}, 0};
      deref.trusted = true;
      hir::HirPlace read{LocalId{0}, {deref}};
      return add_expr(base, hir::HirPlaceRead{read});
    };
    const auto concat = [&](HirExprId left, HirExprId right) -> HirExprId {
      const std::vector<FuncId> operators = matching_static_operators(
          string_type_, interner_.intern("+"), string_type_, string_type_);
      if (operators.empty()) {
        error(span, DiagId::SemaUnsupported, "array formatting requires String operator+");
        return make_error(span);
      }
      std::vector<HirExprId> args{left, right};
      note_call_arguments(operators.front(), 0, args, span);
      return add_expr(string_type_, hir::HirCall{operators.front(), std::move(args)});
    };
    const HirExprId length_init =
        dynamic ? add_expr(types_.isize_type(), hir::HirDynamicLength{array_read()})
                : add_expr(types_.isize_type(),
                           hir::HirIntLiteral{static_cast<std::uint64_t>(types_.info(base).length)});
    const HirStmtId declare_result = add_stmt(hir::HirLocalDecl{
        result_local, build_string_literal("[", span)});
    const HirStmtId declare_length = add_stmt(hir::HirLocalDecl{length_local, length_init});
    const HirStmtId declare_index = add_stmt(hir::HirLocalDecl{
        index_local, add_expr(types_.isize_type(), hir::HirIntLiteral{0})});
    const auto index_read = [&]() { return isize_local_read(index_local); };
    const auto length_read = [&]() { return isize_local_read(length_local); };
    const auto element_read = [&]() -> HirExprId {
      hir::HirProjection deref{
          hir::HirProjection::Kind::Deref, HirExprId{}, 0};
      deref.trusted = true;
      hir::HirPlace read{LocalId{0}, {deref}};
      read.projections.push_back(hir::HirProjection{
          hir::HirProjection::Kind::Index, index_read(), 0, 0});
      return add_expr(element, hir::HirPlaceRead{read});
    };
    // if index != 0 { result = result + ", " }
    const HirExprId nonzero = add_expr(
        types_.bool_type(),
        hir::HirBinary{BinaryOp::NotEqual, index_read(),
                       add_expr(types_.isize_type(), hir::HirIntLiteral{0})});
    const HirExprId separator =
        concat(result_read(), build_string_literal(", ", span));
    const HirStmtId append_separator =
        add_stmt(hir::HirAssign{hir::HirPlace{result_local, {}}, separator});
    const HirStmtId separator_block = add_stmt(hir::HirBlock{{append_separator}});
    const HirStmtId separator_if =
        add_stmt(hir::HirIf{nonzero, separator_block, HirStmtId{}});
    // result = result + element.to_string()
    const HirExprId item_text = build_formattable_to_string(element_read(), element, span);
    if (types_.is_error(unit_.expr(item_text).type)) {
      pending_stmts_.swap(saved_pending);
      current_func_id_ = saved_function;
      current_ = saved_function.valid() ? &unit_.function(saved_function) : nullptr;
      return make_error(span);
    }
    std::vector<HirStmtId> element_prefix;
    element_prefix.swap(pending_stmts_);
    const HirStmtId append_item = add_stmt(hir::HirAssign{
        hir::HirPlace{result_local, {}}, concat(result_read(), item_text)});
    // index = index + 1
    const HirStmtId increment = add_stmt(hir::HirAssign{
        hir::HirPlace{index_local, {}},
        add_expr(types_.isize_type(),
                 hir::HirBinary{BinaryOp::Add, index_read(),
                                add_expr(types_.isize_type(), hir::HirIntLiteral{1})})});
    const HirExprId less = add_expr(
        types_.bool_type(), hir::HirBinary{BinaryOp::Less, index_read(), length_read()});
    std::vector<HirStmtId> loop_statements = std::move(element_prefix);
    loop_statements.push_back(separator_if);
    loop_statements.push_back(append_item);
    loop_statements.push_back(increment);
    const HirStmtId loop_body = add_stmt(hir::HirBlock{std::move(loop_statements)});
    const HirStmtId loop = add_stmt(hir::HirWhile{less, loop_body});
    const HirStmtId append_close = add_stmt(hir::HirAssign{
        hir::HirPlace{result_local, {}},
        concat(result_read(), build_string_literal("]", span))});
    const HirStmtId return_stmt = add_stmt(hir::HirReturn{result_read()});
    const HirStmtId body = add_stmt(hir::HirBlock{
        {declare_result, declare_length, declare_index, loop, append_close, return_stmt}});
    unit_.function(helper).body = body;
    pending_stmts_.swap(saved_pending);
    current_func_id_ = saved_function;
    current_ = saved_function.valid() ? &unit_.function(saved_function) : nullptr;
  }
  std::vector<HirExprId> args;
  HirExprId source = value;
  if (is_place_value(value)) {
    const auto resolved = value_reference_place(value, span, &source);
    if (!resolved.has_value()) return make_error(span);
    args.push_back(add_expr(pointer_type, hir::HirAddressOfRead{source, *resolved}));
  } else {
    const LocalId temp = add_local(
        interner_.intern("$fmt_array_arg" + std::to_string(match_counter_++)), base, false,
        false, span, false);
    merge_origins(temp, expr_origins(value));
    pending_stmts_.push_back(add_stmt(
        hir::HirAssign{hir::HirPlace{temp, {}}, value}));
    args.push_back(add_expr(pointer_type,
                            hir::HirAddressOf{hir::HirPlace{temp, {}}}));
  }
  note_call_arguments(helper, 0, args, span);
  return add_expr(string_type_, hir::HirCall{helper, std::move(args)});
}

HirExprId HirBuilder::build_pointer_to_string(HirExprId value, TypeId pointer_type,
                                              Span span) {
  const TypeId base = types_.unqualified(pointer_type);
  const TypeId element = types_.unqualified(types_.info(base).element);
  if (!types_.is_void(element) && element == types_.char_type()) {
    if (!string_from_cstr_.valid()) {
      error(span, DiagId::SemaUnknownName,
            "the prelude 'String' must declare '__from_cstr' to format C strings");
      return make_error(span);
    }
    return call_string_helper(string_from_cstr_, span, {value});
  }
  if (!types_.is_void(element)) {
    error(span, DiagId::SemaUnsupported,
          "only 'char*' and 'void*' pointers have default formatting");
    return make_error(span);
  }
  // Format the address bits without dereferencing the pointee. A place receiver keeps
  // the null test lazy when formatting a variant payload; an rvalue is evaluated once.
  HirExprId input = value;
  hir::HirPlace place{};
  bool have_place = false;
  if (is_place_value(value) &&
      std::holds_alternative<hir::HirPlaceRead>(unit_.expr(value).data)) {
    HirExprId source = value;
    if (const auto resolved = value_reference_place(value, span, &source);
        resolved.has_value()) {
      place = *resolved;
      have_place = true;
    }
  }
  HirExprId condition_value = value;
  HirExprId cast_value = value;
  if (have_place) {
    // Consume the original read in the null comparison and use the resolved place once
    // for the numeric cast.
    condition_value = input;
    cast_value = unit_.add_expr(base, span, hir::HirPlaceRead{place});
  } else {
    const LocalId temp = add_local(
        interner_.intern("$fmt_pointer" + std::to_string(match_counter_++)), base, false,
        false, span, false);
    merge_origins(temp, expr_origins(value));
    pending_stmts_.push_back(unit_.add_stmt(span, hir::HirAssign{hir::HirPlace{temp, {}}, value}));
    condition_value = unit_.add_expr(base, span, hir::HirPlaceRead{hir::HirPlace{temp, {}}});
    cast_value = unit_.add_expr(base, span, hir::HirPlaceRead{hir::HirPlace{temp, {}}});
  }
  const HirExprId null_value =
      unit_.add_expr(base, span, hir::HirNullLiteral{});
  const HirExprId nonnull = unit_.add_expr(
      types_.bool_type(), span, hir::HirBinary{BinaryOp::NotEqual, condition_value, null_value});
  const HirExprId bits =
      unit_.add_expr(types_.usize_type(), span, hir::HirCast{cast_value});
  const HirExprId hex = call_string_helper(
      string_format_uint_, span,
      {bits, unit_.add_expr(types_.int_type(), span, hir::HirIntLiteral{16}),
       unit_.add_expr(types_.bool_type(), span, hir::HirBoolLiteral{false}),
       unit_.add_expr(types_.isize_type(), span, hir::HirIntLiteral{0}),
       unit_.add_expr(types_.bool_type(), span, hir::HirBoolLiteral{false}),
       unit_.add_expr(types_.bool_type(), span, hir::HirBoolLiteral{false})});
  const auto prefixed = build_static_binary(
      std::nullopt, build_string_literal("0x", span), std::nullopt, hex, BinaryOp::Add, span);
  if (!prefixed.has_value()) return make_error(span);
  return unit_.add_expr(
      string_type_, span,
      hir::HirConditional{nonnull, *prefixed, build_string_literal("null", span)});
}

HirExprId HirBuilder::build_enum_parse(TypeId enum_type, HirExprId text, Span span) {
  const TypeId base = types_.unqualified(enum_type);
  const TypeId option = option_variant_type(base, span);
  if (types_.is_error(option)) return make_error(span);
  const HirExprId input = text;
  const LocalId temp = add_local(
      interner_.intern("$fmt_enum_parse" + std::to_string(match_counter_++)),
      string_type_, false, false, span, false);
  merge_origins(temp, expr_origins(text));
  pending_stmts_.push_back(unit_.add_stmt(
      span, hir::HirAssign{hir::HirPlace{temp, {}}, input}));
  const hir::HirPlace place{temp, {}};
  const auto read_text = [&]() -> HirExprId {
    return unit_.add_expr(string_type_, span, hir::HirPlaceRead{place});
  };
  HirExprId result =
      unit_.add_expr(option, span, hir::HirVariantConstruct{0, {}});
  const std::vector<FuncId> equals = matching_static_operators(
      string_type_, interner_.intern("=="), string_type_, string_type_);
  if (equals.empty()) {
    error(span, DiagId::SemaUnsupported,
          "enum parse requires String operator==");
    return make_error(span);
  }
  const FuncId equality = equals.front();
  const auto& variants = types_.info(base).variants;
  for (auto variant = variants.rbegin(); variant != variants.rend(); ++variant) {
    const HirExprId name = build_string_literal(variant->name, span);
    std::vector<HirExprId> comparison{read_text(), name};
    note_call_arguments(equality, 0, comparison, span);
    const HirExprId condition = unit_.add_expr(
        types_.bool_type(), span, hir::HirCall{equality, std::move(comparison)});
    const HirExprId value =
        unit_.add_expr(base, span, hir::HirIntLiteral{static_cast<std::uint64_t>(variant->value)});
    std::vector<HirExprId> payload{value};
    const HirExprId some =
        unit_.add_expr(option, span, hir::HirVariantConstruct{1, std::move(payload)});
    result = unit_.add_expr(option, span, hir::HirConditional{condition, some, result});
  }
  return result;
}

HirExprId HirBuilder::build_formattable_to_string(HirExprId value, TypeId type,
                                                  Span span) {
  const TypeId base = types_.unqualified(type);
  if (types_.is_error(base)) return make_error(span);
  if (is_formattable_builtin(base)) {
    if (types_.is_enum(base) || types_.is_variant(base)) {
      MethodResolution resolved =
          resolve_method(base, interner_.intern("to_string"));
      if (resolved.found) {
        const hir::HirFunction& function = unit_.function(resolved.id);
        if (function.params.size() != 1 || function.is_static_method ||
            !function.is_const_method ||
            types_.unqualified(function.return_type) != string_type_) {
          error(span, DiagId::SemaUnsupported,
                "to_string override must have the form 'String to_string() const'");
          return make_error(span);
        }
        return call_formattable_method(value, base, resolved.id, span);
      }
      if (resolved.ambiguous) {
        error(span, DiagId::SemaAmbiguous,
              "ambiguous to_string override for '" + type_name(base) + "'");
        return make_error(span);
      }
    }
    return build_builtin_to_string(value, span);
  }
  if (!is_formattable_interface(formattable_interface_) ||
      !class_conforms(base, formattable_interface_)) {
    error(span, DiagId::SemaUnsupported,
          "type '" + type_name(base) +
              "' does not implement 'IFormattable'; declare a 'String to_string() const' "
              "member and ': IFormattable'");
    return make_error(span);
  }
  const std::vector<InterfaceSig>* signatures =
      interface_signatures(formattable_interface_);
  const InterfaceSig* target = nullptr;
  const InternedString method_name = interner_.intern("to_string");
  if (signatures != nullptr) {
    for (const InterfaceSig& signature : *signatures) {
      if (!signature.is_static && !signature.is_operator &&
          signature.name == method_name && signature.params.empty()) {
        target = &signature;
        break;
      }
    }
  }
  if (target == nullptr) {
    error(span, DiagId::SemaUnsupported,
          "the prelude interface 'IFormattable' has no 'to_string()' member");
    return make_error(span);
  }
  // An interface or dynamic interface value dispatches to_string through its itable
  // (09 S09): concrete-class lookup below does not apply.
  const TypeId interface_base =
      types_.is_dynamic_interface(base) ? types_.unqualified(types_.info(base).element)
                                        : base;
  if (types_.is_interface(interface_base)) {
    const std::vector<InterfaceSig>* signatures = dispatchable_signatures(interface_base);
    if (signatures != nullptr) {
      for (std::size_t i = 0; i < signatures->size(); ++i) {
        const InterfaceSig& signature = (*signatures)[i];
        if (signature.is_static || signature.is_operator ||
            signature.name != method_name || !signature.params.empty()) {
          continue;
        }
        return unit_.add_expr(signature.return_type, span,
                              hir::HirDynamicCall{value, interface_base,
                                                  static_cast<std::uint32_t>(i), {}});
      }
    }
  }
  const std::optional<FuncId> method = find_interface_implementation(base, *target);
  if (!method.has_value()) {
    error(span, DiagId::SemaUnsupported,
          "type '" + type_name(base) +
              "' is missing the 'String to_string() const' implementation of "
              "'IFormattable'");
    return make_error(span);
  }
  return call_formattable_method(value, base, *method, span);
}

HirExprId HirBuilder::call_formattable_method(HirExprId value, TypeId base, FuncId method,
                                              Span span) {
  const hir::HirFunction& function = unit_.function(method);
  if (function.params.empty()) return make_error(span);
  const TypeId this_param = function.locals[function.params[0].value()].type;
  std::vector<HirExprId> args;
  if (types_.is_class(base)) {
    HirExprId receiver = value;
    if (unit_.expr(receiver).type != this_param && !convert_to(receiver, this_param)) {
      return make_error(span);
    }
    args.push_back(receiver);
  } else {
    HirExprId source_value = value;
    if (is_place_value(value)) {
      const auto resolved = value_reference_place(value, span, &source_value);
      if (!resolved.has_value()) return make_error(span);
      args.push_back(unit_.add_expr(
          this_param, span, hir::HirAddressOfRead{source_value, *resolved}));
    } else {
      const LocalId temp = add_local(
          interner_.intern("$fmt_receiver" + std::to_string(match_counter_++)),
          base, false, false, span, false);
      merge_origins(temp, expr_origins(value));
      pending_stmts_.push_back(unit_.add_stmt(
          span, hir::HirAssign{hir::HirPlace{temp, {}}, value}));
      args.push_back(unit_.add_expr(
          this_param, span, hir::HirAddressOf{hir::HirPlace{temp, {}}}));
    }
  }
  note_call_arguments(method, 0, args, span);
  return unit_.add_expr(function.return_type, span,
                        hir::HirCall{method, std::move(args)});
}

}  // namespace muc
