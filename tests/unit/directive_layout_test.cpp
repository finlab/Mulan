// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      unit tests for the directive layout probe (hir/directive_layout)
// not:       directive splicing or full HIR lowering
// pass:      tests
// concept:   directive type layout

#include <cstdint>
#include <optional>
#include <string>

#include "base/string_interner.hpp"
#include "config/target_info.hpp"
#include "diag/diagnostic_sink.hpp"
#include "hir/directive_layout.hpp"
#include "source/directive.hpp"
#include "source/source_manager.hpp"
#include "syntax/lex/lexer.hpp"
#include "test_framework.hpp"

namespace {

struct Probe {
  muc::SourceManager sources;
  muc::DiagnosticSink diag;
  muc::StringInterner interner;
  muc::TokenStream tokens;

  explicit Probe(std::string text) {
    const muc::FileId file = sources.add_file("probe.mu", std::move(text));
    tokens = muc::Lexer(sources, file, diag).tokenize();
  }

  [[nodiscard]] std::optional<muc::DirectiveTypeLayout> layout(
      std::string name, std::uint32_t pointer_depth = 0) {
    muc::DirectiveTypeRef ref;
    ref.name = std::move(name);
    ref.pointer_depth = pointer_depth;
    return muc::resolve_directive_type(ref, tokens, {}, sources, interner,
                                       muc::host_target(), 256);
  }
};

}  // namespace

MU_TEST(directive_layout, computes_aggregate_layout) {
  Probe probe("struct P { int x; long y; }\n");
  const auto layout = probe.layout("P");
  CHECK(layout.has_value());
  if (layout.has_value()) {
    CHECK(layout->bits == 128);
    CHECK(layout->align == 8);
  }
}

MU_TEST(directive_layout, pointer_uses_target_width) {
  Probe probe("struct P { int x; }\n");
  const auto layout = probe.layout("P", 1);
  CHECK(layout.has_value());
  if (layout.has_value()) {
    CHECK(layout->bits == static_cast<std::uint64_t>(muc::host_target().pointer_bits));
  }
}

MU_TEST(directive_layout, rejects_forward_by_value_field) {
  Probe probe(
      "struct A { B b; }\n"
      "struct B { int x; }\n");
  CHECK(!probe.layout("A").has_value());
}

MU_TEST(directive_layout, rejects_generic_instances) {
  Probe probe("struct Box<T> { T v; }\n");
  CHECK(!probe.layout("Box").has_value());
}

MU_TEST(directive_layout, resolves_alias_and_enum) {
  Probe probe(
      "struct P { int x; int y; }\n"
      "type Q = P;\n"
      "enum E { A, B }\n");
  const auto alias = probe.layout("Q");
  CHECK(alias.has_value());
  if (alias.has_value()) CHECK(alias->bits == 64);
  const auto enumeration = probe.layout("E");
  CHECK(enumeration.has_value());
  if (enumeration.has_value()) CHECK(enumeration->bits == 32);
}