// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      unit tests for types/type_table.hpp
// not:       HIR/sema behavior
// pass:      tests
// concept:   type

#include <string_view>
#include <vector>

#include "config/target_info.hpp"
#include "test_framework.hpp"
#include "types/type_table.hpp"

namespace {

struct Types {
  muc::TargetInfo target;
  muc::TypeTable table;

  explicit Types(const char* triple)
      : target(muc::parse_target(triple).value()), table(target) {}
};

}  // namespace

MU_TEST(types, builtin_widths_follow_language_rules_not_c_long) {
  Types types("x86_64-pc-windows-msvc");
  CHECK_EQ(types.table.info(types.table.bool_type()).bits, 8u);
  CHECK_EQ(types.table.info(types.table.byte_type()).bits, 8u);
  CHECK_EQ(types.table.info(types.table.char_type()).bits, 8u);
  CHECK_EQ(types.table.info(types.table.short_type()).bits, 16u);
  CHECK_EQ(types.table.info(types.table.int_type()).bits, 32u);
  // The language fixes long/ulong at 64 bits even where C's long is 32.
  CHECK_EQ(types.table.info(types.table.long_type()).bits, 64u);
  CHECK_EQ(types.table.info(types.table.ulong_type()).bits, 64u);
  CHECK_EQ(types.table.info(types.table.float_type()).bits, 32u);
  CHECK_EQ(types.table.info(types.table.double_type()).bits, 64u);
  CHECK_EQ(types.table.info(types.table.usize_type()).bits, 64u);
  CHECK_EQ(types.table.info(types.table.isize_type()).bits, 64u);
  CHECK_EQ(types.table.name(types.table.int_type()), std::string_view("int"));
}

MU_TEST(types, value_depth_counts_value_layers_but_not_handles) {
  Types types("x86_64-pc-windows-msvc");
  const muc::TypeId int4 = types.table.array_of(types.table.int_type(), 4);
  CHECK_EQ(types.table.value_depth(types.table.int_type()), 0u);
  CHECK_EQ(types.table.value_depth(types.table.pointer_to(types.table.int_type())), 0u);
  CHECK_EQ(types.table.value_depth(int4), 1u);
  const muc::TypeId holds_array =
      types.table.struct_type("HoldsArray", {{"a", int4}});
  CHECK_EQ(types.table.value_depth(holds_array), 2u);
  CHECK_EQ(types.table.value_depth(types.table.pointer_to(holds_array)), 0u);
}

MU_TEST(types, pointer_and_array_types_are_interned) {
  Types types("x86_64-pc-windows-msvc");
  const muc::TypeId int_ptr = types.table.pointer_to(types.table.int_type());
  const muc::TypeId int_ptr_again = types.table.pointer_to(types.table.int_type());
  CHECK(int_ptr == int_ptr_again);
  CHECK_EQ(types.table.name(int_ptr), std::string_view("int*"));
  CHECK_EQ(types.table.info(int_ptr).bits, 64u);
  CHECK(types.table.is_pointer(int_ptr));

  const muc::TypeId int4 = types.table.array_of(types.table.int_type(), 4);
  const muc::TypeId int4_again = types.table.array_of(types.table.int_type(), 4);
  CHECK(int4 == int4_again);
  CHECK_EQ(types.table.name(int4), std::string_view("int[4]"));
  CHECK_EQ(types.table.info(int4).bits, 128u);
  CHECK(types.table.array_of(types.table.int_type(), 5) != int4);
}

MU_TEST(types, builtin_lookup_is_by_spelling) {
  Types types("x86_64-unknown-linux-gnu");
  CHECK(types.table.builtin_from("int") == types.table.int_type());
  CHECK(types.table.builtin_from("usize") == types.table.usize_type());
  CHECK(!types.table.builtin_from("String").has_value());
  CHECK(!types.table.builtin_from("int*").has_value());
}

MU_TEST(types, implicit_widening_follows_s02_3_r07) {
  Types types("x86_64-pc-windows-msvc");
  auto& t = types.table;
  CHECK(t.implicitly_convertible(t.byte_type(), t.int_type()));
  CHECK(t.implicitly_convertible(t.char_type(), t.long_type()));
  CHECK(t.implicitly_convertible(t.short_type(), t.int_type()));
  CHECK(t.implicitly_convertible(t.ushort_type(), t.uint_type()));
  CHECK(t.implicitly_convertible(t.int_type(), t.long_type()));
  CHECK(t.implicitly_convertible(t.uint_type(), t.ulong_type()));
  CHECK(t.implicitly_convertible(t.float_type(), t.double_type()));

  CHECK(!t.implicitly_convertible(t.long_type(), t.int_type()));
  CHECK(!t.implicitly_convertible(t.int_type(), t.uint_type()));
  CHECK(!t.implicitly_convertible(t.char_type(), t.byte_type()));
  CHECK(!t.implicitly_convertible(t.bool_type(), t.int_type()));
  CHECK(t.implicitly_convertible(t.int_type(), t.float_type()));
  CHECK(t.implicitly_convertible(t.int_type(), t.double_type()));
  CHECK(!t.implicitly_convertible(t.double_type(), t.float_type()));
  CHECK(!t.implicitly_convertible(t.usize_type(), t.long_type()));

  const muc::TypeId int_ptr = t.pointer_to(t.int_type());
  CHECK(t.implicitly_convertible(t.null_type(), int_ptr));
  CHECK(!t.implicitly_convertible(int_ptr, t.null_type()));
}

MU_TEST(types, numeric_conversion_follows_value_range_r1) {
  Types types("x86_64-pc-windows-msvc");
  auto& t = types.table;
  // Same-signed integer widening by storage width.
  CHECK(t.implicitly_convertible(t.byte_type(), t.short_type()));
  CHECK(t.implicitly_convertible(t.short_type(), t.int_type()));
  CHECK(t.implicitly_convertible(t.int_type(), t.long_type()));
  CHECK(t.implicitly_convertible(t.uint_type(), t.ulong_type()));
  CHECK(t.implicitly_convertible(t.ushort_type(), t.uint_type()));
  // Unsigned → signed requires a strictly wider target.
  CHECK(t.implicitly_convertible(t.byte_type(), t.int_type()));
  CHECK(t.implicitly_convertible(t.ushort_type(), t.long_type()));
  CHECK(t.implicitly_convertible(t.uint_type(), t.long_type()));
  CHECK(!t.implicitly_convertible(t.uint_type(), t.int_type()));
  // Signed → unsigned is never implicit.
  CHECK(!t.implicitly_convertible(t.int_type(), t.uint_type()));
  CHECK(!t.implicitly_convertible(t.long_type(), t.ulong_type()));
  CHECK(!t.implicitly_convertible(t.char_type(), t.byte_type()));
  // Integer → floating-point is allowed (precision loss accepted).
  CHECK(t.implicitly_convertible(t.int_type(), t.float_type()));
  CHECK(t.implicitly_convertible(t.int_type(), t.double_type()));
  CHECK(t.implicitly_convertible(t.long_type(), t.double_type()));
  CHECK(t.implicitly_convertible(t.ulong_type(), t.double_type()));
  // Float → double only; double → float and float → integer are never implicit.
  CHECK(t.implicitly_convertible(t.float_type(), t.double_type()));
  CHECK(!t.implicitly_convertible(t.double_type(), t.float_type()));
  CHECK(!t.implicitly_convertible(t.float_type(), t.int_type()));
  CHECK(!t.implicitly_convertible(t.double_type(), t.int_type()));
  // isize/usize participate by pointer width (64 on this target).
  CHECK(t.implicitly_convertible(t.int_type(), t.isize_type()));
  CHECK(t.implicitly_convertible(t.isize_type(), t.long_type()));
  CHECK(!t.implicitly_convertible(t.isize_type(), t.int_type()));
  CHECK(t.implicitly_convertible(t.uint_type(), t.usize_type()));
  CHECK(!t.implicitly_convertible(t.usize_type(), t.long_type()));
  CHECK(!t.implicitly_convertible(t.long_type(), t.usize_type()));
}

MU_TEST(types, numeric_join_prefers_pointer_width_and_rejects_mixed_sign) {
  Types types("x86_64-pc-windows-msvc");
  auto& t = types.table;
  // The wider side wins.
  CHECK(t.common_numeric_type(t.int_type(), t.long_type()) == t.long_type());
  CHECK(t.common_numeric_type(t.long_type(), t.int_type()) == t.long_type());
  CHECK(t.common_numeric_type(t.int_type(), t.double_type()) == t.double_type());
  CHECK(t.common_numeric_type(t.float_type(), t.double_type()) == t.double_type());
  CHECK(t.common_numeric_type(t.int_type(), t.isize_type()) == t.isize_type());
  // Equal value range prefers the pointer-width form.
  CHECK(t.common_numeric_type(t.long_type(), t.isize_type()) == t.isize_type());
  CHECK(t.common_numeric_type(t.isize_type(), t.long_type()) == t.isize_type());
  CHECK(t.common_numeric_type(t.ulong_type(), t.usize_type()) == t.usize_type());
  CHECK(t.common_numeric_type(t.usize_type(), t.ulong_type()) == t.usize_type());
  // Incompatible pairs have no common type.
  CHECK(!t.common_numeric_type(t.int_type(), t.uint_type()).valid());
  CHECK(!t.common_numeric_type(t.uint_type(), t.int_type()).valid());
  CHECK(!t.common_numeric_type(t.long_type(), t.ulong_type()).valid());
  CHECK(!t.common_numeric_type(t.char_type(), t.byte_type()).valid());
  // Same type returns itself.
  CHECK(t.common_numeric_type(t.int_type(), t.int_type()) == t.int_type());
}

MU_TEST(types, explicit_conversions_follow_s02_3_r07) {
  Types types("x86_64-pc-windows-msvc");
  auto& t = types.table;
  CHECK(t.explicitly_convertible(t.long_type(), t.int_type()));
  CHECK(t.explicitly_convertible(t.int_type(), t.uint_type()));
  CHECK(t.explicitly_convertible(t.float_type(), t.int_type()));
  CHECK(t.explicitly_convertible(t.int_type(), t.double_type()));
  CHECK(t.explicitly_convertible(t.char_type(), t.byte_type()));

  const muc::TypeId int_ptr = t.pointer_to(t.int_type());
  CHECK(t.explicitly_convertible(t.long_type(), int_ptr));
  CHECK(t.explicitly_convertible(int_ptr, t.long_type()));
  CHECK(t.explicitly_convertible(int_ptr, int_ptr));
  CHECK(t.explicitly_convertible(t.null_type(), int_ptr));

  CHECK(!t.explicitly_convertible(t.bool_type(), t.int_type()));
  CHECK(!t.explicitly_convertible(t.int_type(), t.bool_type()));
  CHECK(!t.explicitly_convertible(int_ptr, t.array_of(t.int_type(), 4)));
}

MU_TEST(types, struct_layout_uses_natural_alignment) {
  Types types("x86_64-pc-windows-msvc");
  auto& t = types.table;
  const muc::TypeId point = t.struct_type(
      "Point", {{"x", t.int_type()}, {"y", t.int_type()}});
  const muc::TypeInfo& info = t.info(point);
  CHECK(t.is_struct(point));
  CHECK_EQ(info.bits, 64u);
  CHECK_EQ(info.align, 4u);
  CHECK_EQ(info.fields.size(), 2u);
  CHECK_EQ(info.fields[0].offset, 0u);
  CHECK_EQ(info.fields[1].offset, 4u);
  CHECK(t.named_type("Point") == point);

  const muc::TypeId mixed =
      t.struct_type("Mixed", {{"b", t.byte_type()}, {"i", t.int_type()}});
  CHECK_EQ(t.info(mixed).fields[1].offset, 4u);
  CHECK_EQ(t.info(mixed).bits, 64u);  // padded to the 4-byte alignment
}

MU_TEST(types, enum_layout_and_conversions) {
  Types types("x86_64-pc-windows-msvc");
  auto& t = types.table;
  const muc::TypeId color =
      t.enum_type("Color", {{"Red", 0}, {"Green", 3}, {"Blue", 4}});
  CHECK(t.is_enum(color));
  CHECK_EQ(t.info(color).bits, 32u);
  CHECK_EQ(t.info(color).align, 4u);
  CHECK_EQ(t.info(color).variants.size(), 3u);
  CHECK_EQ(t.info(color).variants[1].value, 3);
  CHECK(t.named_type("Color") == color);
  CHECK(t.enum_underlying(color) == t.int_type());
  CHECK(t.is_signed_enum(color));

  CHECK(t.explicitly_convertible(color, t.int_type()));
  CHECK(t.explicitly_convertible(t.int_type(), color));
  CHECK(!t.implicitly_convertible(color, t.int_type()));
  CHECK(!t.explicitly_convertible(color, t.bool_type()));
}

MU_TEST(types, enum_underlying_type_controls_layout_and_signedness) {
  Types types("x86_64-pc-windows-msvc");
  auto& t = types.table;
  const muc::TypeId small =
      t.enum_type("Small", {{"A", 0}, {"B", 200}}, t.byte_type());
  CHECK_EQ(t.info(small).bits, 8u);
  CHECK_EQ(t.info(small).align, 1u);
  CHECK(t.enum_underlying(small) == t.byte_type());
  CHECK(!t.is_signed_enum(small));

  const muc::TypeId signed_char =
      t.enum_type("SignedChar", {{"Neg", -1}}, t.char_type());
  CHECK_EQ(t.info(signed_char).bits, 8u);
  CHECK(t.enum_underlying(signed_char) == t.char_type());
  CHECK(t.is_signed_enum(signed_char));

  const muc::TypeId wide =
      t.enum_type("Wide", {{"Big", 5000000000}}, t.long_type());
  CHECK_EQ(t.info(wide).bits, 64u);
  CHECK(t.info(wide).align == t.info(t.long_type()).align);
  CHECK(t.is_signed_enum(wide));

  CHECK(t.integer_value_fits(t.byte_type(), 0));
  CHECK(t.integer_value_fits(t.byte_type(), 255));
  CHECK(!t.integer_value_fits(t.byte_type(), 256));
  CHECK(!t.integer_value_fits(t.byte_type(), -1));
  CHECK(t.integer_value_fits(t.char_type(), -128));
  CHECK(!t.integer_value_fits(t.char_type(), 128));
  CHECK(t.integer_value_fits(t.uint_type(), 4294967295));
  CHECK(!t.integer_value_fits(t.uint_type(), -1));
  CHECK(t.integer_value_fits(t.long_type(), -9223372036854775807 - 1));
}

MU_TEST(types, union_layout_puts_every_member_at_zero) {
  Types types("x86_64-pc-windows-msvc");
  auto& t = types.table;
  const muc::TypeId id =
      t.union_type("U", {{"i", t.int_type()}, {"d", t.double_type()}});
  CHECK(t.is_union(id));
  CHECK_EQ(t.info(id).fields.size(), 2u);
  CHECK_EQ(t.info(id).fields[0].offset, 0u);
  CHECK_EQ(t.info(id).fields[1].offset, 0u);
  CHECK_EQ(t.info(id).bits, 64u);  // largest member, padded to alignment
  CHECK_EQ(t.info(id).align, 8u);
}

MU_TEST(types, packed_and_aligned_layouts) {
  Types types("x86_64-pc-windows-msvc");
  auto& t = types.table;
  const muc::TypeId packed = t.struct_type(
      "P", {{"a", t.byte_type()}, {"b", t.int_type()}}, true, 0);
  CHECK_EQ(t.info(packed).align, 1u);
  CHECK_EQ(t.info(packed).fields[1].offset, 1u);
  CHECK_EQ(t.info(packed).bits, 40u);  // 1 + 4 bytes, no padding

  const muc::TypeId aligned =
      t.struct_type("A", {{"x", t.int_type()}}, false, 16);
  CHECK_EQ(t.info(aligned).align, 16u);
  CHECK_EQ(t.info(aligned).bits, 128u);

  const muc::TypeId packed_aligned = t.struct_type(
      "B", {{"a", t.byte_type()}, {"b", t.int_type()}}, true, 8);
  CHECK_EQ(t.info(packed_aligned).align, 8u);
  CHECK_EQ(t.info(packed_aligned).fields[1].offset, 1u);
  CHECK_EQ(t.info(packed_aligned).bits, 64u);

  const muc::TypeId packed_union = t.union_type(
      "U", {{"a", t.byte_type()}, {"b", t.int_type()}}, true, 0);
  CHECK_EQ(t.info(packed_union).align, 1u);
  CHECK_EQ(t.info(packed_union).bits, 32u);
}

MU_TEST(types, class_layout_uses_a_pointer_handle_and_heap_object) {
  Types types("x86_64-pc-windows-msvc");
  auto& t = types.table;
  const muc::TypeId id =
      t.class_type("C", {{"x", t.int_type()}, {"y", t.int_type()}});
  CHECK(t.is_class(id));
  CHECK_EQ(t.info(id).bits, 64u);   // handle
  CHECK_EQ(t.info(id).align, 8u);
  CHECK_EQ(t.info(id).object_bits, 192u);  // 16-byte header + two ints
  CHECK_EQ(t.info(id).object_align, 8u);
  CHECK_EQ(t.info(id).borrow_offset, 8u);
  CHECK_EQ(t.info(id).borrow_bits, 32u);
  CHECK_EQ(t.info(id).gate_offset, 0u);
  CHECK_EQ(t.info(id).fields[0].offset, 16u);
  CHECK_EQ(t.info(id).fields[1].offset, 20u);
}

MU_TEST(types, shared_class_layout_has_a_gate_slot_and_32_bit_borrow) {
  Types types("x86_64-pc-windows-msvc");
  auto& t = types.table;
  const auto placeholder = t.declare_aggregate_type("Shared", "Shared", true);
  t.complete_class(placeholder, {{"v", t.int_type()}}, true);
  CHECK(t.is_shared_class(placeholder));
  CHECK_EQ(t.info(placeholder).object_bits, 192u);  // 16-byte header + int + padding
  CHECK_EQ(t.info(placeholder).borrow_offset, 4u);
  CHECK_EQ(t.info(placeholder).borrow_bits, 32u);
  CHECK_EQ(t.info(placeholder).gate_offset, 8u);
  CHECK_EQ(t.info(placeholder).fields[0].offset, 16u);
}

MU_TEST(types, variant_layout_has_tag_and_payload_area) {
  Types types("x86_64-pc-windows-msvc");
  auto& t = types.table;
  muc::VariantAlt a;
  a.name = "A";
  muc::VariantAlt b;
  b.name = "B";
  b.payload.push_back(t.int_type());
  muc::VariantAlt pair;
  pair.name = "Pair";
  pair.payload.push_back(t.int_type());
  pair.payload.push_back(t.int_type());
  const muc::TypeId id = t.variant_type("V", "V", {a, b, pair});
  CHECK(t.is_variant(id));
  CHECK_EQ(t.info(id).align, 4u);
  CHECK_EQ(t.info(id).payload_offset, 4u);
  CHECK_EQ(t.info(id).bits, 96u);  // tag 4 + payload 8
  CHECK_EQ(t.info(id).alternatives.size(), 3u);
  CHECK_EQ(t.info(id).alternatives[2].payload_offsets[0], 0u);
  CHECK_EQ(t.info(id).alternatives[2].payload_offsets[1], 4u);
}


MU_TEST(types, needs_lifecycle_follows_the_payload_tree) {
  Types types("x86_64-pc-windows-msvc");
  auto& t = types.table;
  CHECK(!t.needs_lifecycle(t.int_type()));
  const muc::TypeId cls = t.class_type("C", {{"x", t.int_type()}});
  CHECK(t.needs_lifecycle(cls));
  CHECK(t.needs_lifecycle(t.dynamic_array_of(t.int_type())));

  muc::VariantAlt some;
  some.name = "Some";
  some.payload.push_back(t.int_type());
  muc::VariantAlt none;
  none.name = "None";
  CHECK(!t.needs_lifecycle(t.variant_type("OptionInt", "Option<int>", {some, none})));

  muc::VariantAlt some_c;
  some_c.name = "Some";
  some_c.payload.push_back(cls);
  const muc::TypeId option_c =
      t.variant_type("OptionC", "Option<C>", {some_c, none});
  CHECK(t.needs_lifecycle(option_c));

  CHECK(!t.needs_lifecycle(t.struct_type("Plain", {{"v", t.int_type()}})));
  CHECK(t.needs_lifecycle(t.struct_type("Holder", {{"c", cls}})));
  CHECK(t.needs_lifecycle(t.struct_type("Nested", {{"o", option_c}})));
  CHECK(t.needs_lifecycle(t.array_of(cls, 2)));
  CHECK(!t.needs_lifecycle(t.array_of(t.int_type(), 3)));
}

MU_TEST(types, integer_range_checks) {
  Types types("x86_64-pc-windows-msvc");
  auto& t = types.table;
  CHECK(t.integer_fits(t.int_type(), 0x7FFFFFFFu));
  CHECK(!t.integer_fits(t.int_type(), 0x80000000u));
  CHECK(t.integer_fits(t.uint_type(), 0xFFFFFFFFu));
  CHECK(t.integer_fits(t.long_type(), 0x7FFFFFFFFFFFFFFFull));
  CHECK(!t.integer_fits(t.long_type(), 0x8000000000000000ull));
  CHECK(t.integer_fits(t.ulong_type(), 0xFFFFFFFFFFFFFFFFull));
  CHECK(t.integer_fits(t.byte_type(), 255));
  CHECK(!t.integer_fits(t.byte_type(), 256));
  CHECK(t.integer_fits(t.char_type(), 127));
  CHECK(!t.integer_fits(t.char_type(), 128));
}

MU_TEST(types, dynamic_and_fixed_arrays_have_distinct_identities) {
  Types types("x86_64-unknown-linux-gnu");
  auto& t = types.table;
  const auto dynamic = t.dynamic_array_of(t.byte_type());
  const auto fixed = t.array_of(t.byte_type(), 0xFFFFFF00u);
  CHECK(dynamic != fixed);
  CHECK(t.kind(fixed) == muc::TypeKind::Array);
  CHECK_EQ(t.info(fixed).length, 0xFFFFFF00u);
  CHECK_EQ(t.dynamic_array_of(t.byte_type()), dynamic);
}

MU_TEST(types, qualification_conversions_preserve_array_shape) {
  Types types("x86_64-unknown-linux-gnu");
  auto& t = types.table;
  const auto i = t.int_type();
  const auto ci = t.const_type(i);
  CHECK(t.implicitly_convertible(t.array_of(i, 2), t.array_of(ci, 2)));
  CHECK(t.implicitly_convertible(t.dynamic_array_of(i), t.dynamic_array_of(ci)));
  CHECK(!t.implicitly_convertible(t.array_of(i, 2), t.array_of(ci, 3)));
  CHECK(!t.implicitly_convertible(t.array_of(i, 2), t.dynamic_array_of(ci)));
  CHECK(!t.implicitly_convertible(t.dynamic_array_of(i), t.array_of(ci, 2)));
}

MU_TEST(types, numeric_widening_preserves_top_level_const_rules) {
  Types types("x86_64-unknown-linux-gnu");
  auto& t = types.table;
  CHECK(t.implicitly_convertible(t.byte_type(), t.const_type(t.int_type())));
  CHECK(t.implicitly_convertible(t.const_type(t.uint_type()), t.const_type(t.ulong_type())));
  CHECK(!t.implicitly_convertible(t.long_type(), t.const_type(t.int_type())));
}

MU_TEST(types, const_views_track_completion_of_forward_declared_structs) {
  Types types("x86_64-unknown-linux-gnu");
  auto& t = types.table;
  const auto item = t.declare_aggregate_type("Item", "Item", false);
  const auto view = t.const_type(item);
  CHECK(!t.is_complete(view));
  t.complete_struct(item, {{"x", t.long_type()}}, false, 0);
  CHECK(t.is_complete(view));
  const auto wrapper = t.struct_type("Wrapper", {{"item", view}});
  CHECK_EQ(t.info(wrapper).bits, 64u);
  CHECK_EQ(t.info(wrapper).align, 8u);
}

MU_TEST(types, nested_array_layout_tracks_forward_declared_elements) {
  Types types("x86_64-unknown-linux-gnu");
  auto& t = types.table;
  const auto item = t.declare_aggregate_type("Item", "Item", false);
  const auto row = t.array_of(item, 2);
  const auto grid = t.array_of(row, 3);
  t.complete_struct(item, {{"x", t.long_type()}}, false, 0);
  CHECK_EQ(t.info(grid).bits, 384u);
  CHECK_EQ(t.info(grid).align, 8u);
  const auto wrapper = t.struct_type("Wrapper", {{"cells", grid}});
  CHECK_EQ(t.info(wrapper).bits, 384u);

  const auto node = t.declare_aggregate_type("Node", "Node", true);
  const auto handles = t.array_of(t.const_type(node), 2);
  CHECK(t.is_complete(handles));  // handle width is independent of the class body
  CHECK_EQ(t.info(handles).bits, 128u);
  t.complete_class(node, {{"children", handles}});
  CHECK_EQ(t.info(node).object_bits, 256u);
}

MU_TEST(types, plain_char_is_signed_on_every_target) {
  Types msvc("x86_64-pc-windows-msvc");
  CHECK(msvc.table.is_signed_integer(msvc.table.char_type()));
  Types aarch64("aarch64-unknown-linux-gnu");
  CHECK(aarch64.table.is_signed_integer(aarch64.table.char_type()));
  CHECK(aarch64.table.is_signed_integer(aarch64.table.long_type()));
  CHECK(!aarch64.table.is_signed_integer(aarch64.table.ulong_type()));
}

MU_TEST(types, class_object_layout_rejects_offsets_and_sizes_that_do_not_fit) {
  Types types("x86_64-unknown-linux-gnu");
  const auto huge = types.table.array_of(types.table.byte_type(), 0xFFFFFFFFu);
  const auto klass =
      types.table.class_type("HugeClass", "HugeClass", {{"payload", huge}});
  CHECK(!types.table.layout_valid(klass));
  CHECK_EQ(types.table.info(klass).object_bits, 0u);

  const auto placeholder =
      types.table.declare_aggregate_type("HugeClass2", "HugeClass2", true);
  types.table.complete_class(placeholder, {{"payload", huge}});
  CHECK(!types.table.layout_valid(placeholder));
  CHECK(!types.table.is_complete(placeholder));
}

MU_TEST(types, variant_payload_layout_rejects_truncated_offsets) {
  Types types("x86_64-unknown-linux-gnu");
  const auto huge = types.table.array_of(types.table.byte_type(), 0xFFFFFFFFu);
  const auto variant = types.table.declare_variant("WidePayload", "WidePayload");
  types.table.complete_variant(
      variant, {muc::VariantAlt{"Wide", {huge, types.table.byte_type(), types.table.byte_type()}, {}}});
  CHECK(!types.table.layout_valid(variant));
  CHECK(!types.table.is_complete(variant));
  CHECK_EQ(types.table.info(variant).bits, 0u);
}

MU_TEST(types, static_array_element_size_overflow_is_rejected) {
  Types types("x86_64-unknown-linux-gnu");
  auto& t = types.table;
  const auto inner = t.array_of(t.byte_type(), 0xFFFFFFFFu);
  const auto outer = t.array_of(inner, 0xFFFFFFFFu);
  CHECK(!t.layout_valid(outer));
  CHECK_EQ(t.info(outer).bits, 0u);
  CHECK(!t.is_complete(outer));
}

MU_TEST(types, struct_field_start_beyond_uint32_is_rejected) {
  Types types("x86_64-unknown-linux-gnu");
  auto& t = types.table;
  const auto huge = t.array_of(t.byte_type(), 0xFFFFFFFFu);
  const auto s = t.struct_type("WideStruct", {{"a", huge}, {"b", t.int_type()}});
  CHECK(!t.layout_valid(s));
  CHECK(!t.is_complete(s));
  const auto placeholder = t.declare_aggregate_type("WideStruct2", "WideStruct2", false);
  t.complete_struct(placeholder, {{"a", huge}, {"b", t.int_type()}}, false, 0);
  CHECK(!t.layout_valid(placeholder));
  CHECK(!t.is_complete(placeholder));
}

MU_TEST(types, union_with_invalid_nested_array_is_rejected) {
  Types types("x86_64-unknown-linux-gnu");
  auto& t = types.table;
  const auto inner = t.array_of(t.byte_type(), 0xFFFFFFFFu);
  const auto overflowed = t.array_of(inner, 0xFFFFFFFFu);
  const auto u = t.union_type("BadUnion", {{"a", overflowed}, {"b", t.int_type()}});
  CHECK(!t.layout_valid(u));
  CHECK(!t.is_complete(u));
  CHECK_EQ(t.info(u).bits, 0u);
}

MU_TEST(types, empty_struct_is_a_zero_sized_layout) {
  Types types("x86_64-unknown-linux-gnu");
  auto& t = types.table;
  const auto empty = t.struct_type("Empty", std::vector<muc::StructFieldSpec>{});
  CHECK(t.is_complete(empty));
  CHECK(t.has_layout(empty));
  CHECK_EQ(t.info(empty).bits, 0u);
  CHECK_EQ(t.info(empty).align, 1u);

  const auto only = t.struct_type(
      "OnlyZst", {{"a", empty}, {"b", empty}});
  CHECK(t.is_complete(only));
  CHECK(t.has_layout(only));
  CHECK_EQ(t.info(only).bits, 0u);
  CHECK_EQ(t.info(only).align, 1u);
  CHECK_EQ(t.info(only).fields.size(), 2u);
  CHECK_EQ(t.info(only).fields[0].offset, 0u);
  CHECK_EQ(t.info(only).fields[1].offset, 0u);

  const auto holder =
      t.struct_type("Holder", {{"b", t.byte_type()}, {"e", empty}, {"x", t.int_type()}});
  CHECK(t.is_complete(holder));
  CHECK(t.has_layout(holder));
  CHECK_EQ(t.info(holder).bits, 64u);
  CHECK_EQ(t.info(holder).align, 4u);
  CHECK_EQ(t.info(holder).fields[1].offset, 1u);
  CHECK_EQ(t.info(holder).fields[2].offset, 4u);
}

MU_TEST(types, zero_sized_static_array_is_layout_ready) {
  Types types("x86_64-unknown-linux-gnu");
  auto& t = types.table;
  const auto empty = t.struct_type("Empty", std::vector<muc::StructFieldSpec>{});
  const auto array = t.array_of(empty, 4);
  CHECK(t.is_complete(array));
  CHECK(t.has_layout(array));
  CHECK_EQ(t.info(array).bits, 0u);
  CHECK_EQ(t.info(array).align, 1u);
  CHECK_EQ(t.info(array).length, 4u);
}
