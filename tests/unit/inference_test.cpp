// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      unit tests for builder-local inference variables
// not:       HIR lowering behavior
// pass:      tests
// concept:   inference variables

#include <string_view>

#include "config/target_info.hpp"
#include "hir/builder/inference.hpp"
#include "test_framework.hpp"
#include "types/type_table.hpp"

namespace {

struct InferenceFixture {
  muc::TargetInfo target;
  muc::TypeTable table;
  muc::InferenceContext context;

  explicit InferenceFixture(const char* triple)
      : target(muc::parse_target(triple).value()), table(target), context(table) {}
};

}  // namespace

MU_TEST(inference, type_table_tracks_inference_leaves) {
  InferenceFixture fixture("x86_64-pc-windows-msvc");
  muc::TypeId var = fixture.table.infer_var("?T");
  CHECK(fixture.table.is_infer(var));
  CHECK(fixture.table.contains_infer(var));
  CHECK(!fixture.table.is_error(var));
  CHECK_EQ(fixture.table.name(var), std::string_view("?T"));

  muc::TypeId pointer = fixture.table.pointer_to(var);
  CHECK(fixture.table.contains_infer(pointer));
  CHECK(!fixture.table.is_infer(pointer));

  const std::vector<muc::VariantAlt> alternatives{{"None", {}, {}}, {"Some", {var}, {}}};
  muc::TypeId option = fixture.table.variant_type("Option<test>", "Option<?T>", alternatives);
  CHECK(fixture.table.contains_infer(option));
  CHECK(!fixture.table.layout_valid(option));
  CHECK_EQ(fixture.table.info(option).alternatives.size(), 2u);
  CHECK_EQ(fixture.table.info(option).alternatives[1].payload[0], var);
}

MU_TEST(inference, bindings_respect_origin_priority) {
  InferenceFixture fixture("x86_64-pc-windows-msvc");
  muc::TypeId var = fixture.context.add_var(muc::InternedString{}, "?U", muc::Span{});
  const muc::TypeId int_type = fixture.table.int_type();
  const muc::TypeId long_type = fixture.table.long_type();
  CHECK(fixture.context.bind(var, int_type, muc::InferenceOrigin::Expected, muc::Span{}));
  CHECK_EQ(fixture.context.resolve(var), int_type);
  // A higher-priority argument binding overrides the expected type.
  CHECK(fixture.context.bind(var, long_type, muc::InferenceOrigin::Argument, muc::Span{}));
  CHECK_EQ(fixture.context.resolve(var), long_type);
  // A lower-priority expected binding does not override.
  CHECK(fixture.context.bind(var, int_type, muc::InferenceOrigin::Expected, muc::Span{}));
  CHECK_EQ(fixture.context.resolve(var), long_type);
  // Same-priority disagreement is a conflict.
  CHECK(!fixture.context.bind(var, int_type, muc::InferenceOrigin::Argument, muc::Span{}));
  CHECK(fixture.context.find(var)->conflict_type.has_value());
}
