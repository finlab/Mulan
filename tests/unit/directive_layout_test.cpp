// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      unit tests for the directive layout probe (hir/directive_layout)
// not:       directive splicing or full HIR lowering
// pass:      tests
// concept:   directive type layout

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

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
      std::string name, std::vector<muc::DirectiveTypeOp> ops = {}) {
    muc::DirectiveTypeRef ref;
    ref.name = std::move(name);
    ref.ops = std::move(ops);
    return muc::resolve_directive_type(ref, tokens, {}, sources, interner,
                                       muc::host_target(), 256);
  }

  [[nodiscard]] std::optional<muc::DirectiveTypeLayout> layout_ref(
      muc::DirectiveTypeRef ref) {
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
  const auto layout =
      probe.layout("P", {muc::DirectiveTypeOp{muc::DirectiveTypeOpKind::Pointer, 0}});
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

MU_TEST(directive_layout, computes_fixed_array_layout) {
  Probe probe("struct P { int x; long y; }\n");
  using Op = muc::DirectiveTypeOp;
  using Kind = muc::DirectiveTypeOpKind;
  const auto int4 = probe.layout("int", {Op{Kind::FixedArray, 4}});
  CHECK(int4.has_value());
  if (int4.has_value()) {
    CHECK(int4->bits == 128);
    CHECK(int4->align == 4);
  }
  const auto p2 = probe.layout("P", {Op{Kind::FixedArray, 2}});
  CHECK(p2.has_value());
  if (p2.has_value()) {
    CHECK(p2->bits == 256);
    CHECK(p2->align == 8);
  }
  const auto rows = probe.layout("int", {Op{Kind::FixedArray, 4}, Op{Kind::FixedArray, 2}});
  CHECK(rows.has_value());
  if (rows.has_value()) CHECK(rows->bits == 256);
  const auto pointer_rows =
      probe.layout("int", {Op{Kind::Pointer, 0}, Op{Kind::FixedArray, 4}});
  CHECK(pointer_rows.has_value());
  if (pointer_rows.has_value()) {
    CHECK(pointer_rows->bits ==
          4 * static_cast<std::uint64_t>(muc::host_target().pointer_bits));
  }
  const auto row_pointer =
      probe.layout("int", {Op{Kind::FixedArray, 4}, Op{Kind::Pointer, 0}});
  CHECK(row_pointer.has_value());
  if (row_pointer.has_value()) {
    CHECK(row_pointer->bits == static_cast<std::uint64_t>(muc::host_target().pointer_bits));
  }
  const auto dynamic = probe.layout("int", {Op{Kind::DynamicArray, 0}});
  CHECK(dynamic.has_value());
  if (dynamic.has_value()) {
    CHECK(dynamic->bits == static_cast<std::uint64_t>(muc::host_target().pointer_bits));
  }
}

MU_TEST(directive_layout, rejects_array_of_incomplete_aggregate) {
  Probe probe(
      "struct A { B b; }\n"
      "struct B { int x; }\n");
  using Op = muc::DirectiveTypeOp;
  CHECK(!probe.layout("A", {Op{muc::DirectiveTypeOpKind::FixedArray, 2}}).has_value());
  CHECK(probe.layout("B", {Op{muc::DirectiveTypeOpKind::FixedArray, 2}}).has_value());
}

MU_TEST(directive_layout, resolver_cache_never_crosses_prefix_ends) {
  muc::SourceManager sources;
  muc::DiagnosticSink lex_diag;
  muc::StringInterner interner;
  const muc::FileId file =
      sources.add_file("cache.mu", "struct A { int x; }\nstruct B { int y; }\n");
  const muc::TokenStream full = muc::Lexer(sources, file, lex_diag).tokenize();
  std::size_t first_close = full.tokens.size();
  for (std::size_t i = 0; i < full.tokens.size(); ++i) {
    if (full.tokens[i].kind == muc::TokenKind::RBrace) {
      first_close = i;
      break;
    }
  }
  CHECK(first_close < full.tokens.size());
  const auto make_prefix = [&](std::size_t end) {
    muc::TokenStream out;
    out.file = file;
    out.tokens.assign(full.tokens.begin(),
                      full.tokens.begin() + static_cast<std::ptrdiff_t>(end));
    muc::Token eof;
    eof.kind = muc::TokenKind::EndOfFile;
    if (!out.tokens.empty()) eof.span = out.tokens.back().span;
    out.tokens.push_back(eof);
    return out;
  };
  const muc::TokenStream first = make_prefix(first_close + 1);
  muc::DirectiveLayoutResolver resolver(sources, interner, muc::host_target(), 256);
  muc::DirectiveTypeRef a;
  a.name = "A";
  muc::DirectiveTypeRef b;
  b.name = "B";
  CHECK(resolver.resolve(a, first, {}, {}).has_value());
  CHECK(resolver.resolve(b, full, {}, {}).has_value());
  // Filling the cache with the later prefix must not let B resolve at the earlier end.
  CHECK(!resolver.resolve(b, first, {}, {}).has_value());
  CHECK(resolver.resolve(a, first, {}, {}).has_value());
}

MU_TEST(directive_layout, resolves_generic_instances) {
  Probe probe(
      "struct Box<T> { T v; }\n"
      "struct Pair<A, B> { A first; B second; }\n"
      "struct Node<T> { Node<T>* next; T v; }\n"
      "class CBox<T> { T v; }\n");
  const auto named = [](std::string name) {
    muc::DirectiveTypeRef ref;
    ref.name = std::move(name);
    return ref;
  };
  const auto generic = [](std::string name, std::vector<muc::DirectiveTypeRef> args) {
    muc::DirectiveTypeRef ref;
    ref.name = std::move(name);
    ref.type_args = std::move(args);
    return ref;
  };
  const auto box_int = probe.layout_ref(generic("Box", {named("int")}));
  CHECK(box_int.has_value());
  if (box_int.has_value()) {
    CHECK(box_int->bits == 32);
    CHECK(box_int->align == 4);
  }
  const auto box_long = probe.layout_ref(generic("Box", {named("long")}));
  CHECK(box_long.has_value());
  if (box_long.has_value()) {
    CHECK(box_long->bits == 64);
    CHECK(box_long->align == 8);
  }
  const auto box_box = probe.layout_ref(generic("Box", {generic("Box", {named("int")})}));
  CHECK(box_box.has_value());
  if (box_box.has_value()) CHECK(box_box->bits == 32);
  const auto pair =
      probe.layout_ref(generic("Pair", {named("int"), named("long")}));
  CHECK(pair.has_value());
  if (pair.has_value()) {
    CHECK(pair->bits == 128);
    CHECK(pair->align == 8);
  }
  const auto node = probe.layout_ref(generic("Node", {named("int")}));
  CHECK(node.has_value());
  if (node.has_value()) {
    CHECK(node->bits == 2 * static_cast<std::uint64_t>(muc::host_target().pointer_bits));
    CHECK(node->align == muc::host_target().pointer_align);
  }
  const auto cbox = probe.layout_ref(generic("CBox", {named("int")}));
  CHECK(cbox.has_value());
  if (cbox.has_value()) {
    CHECK(cbox->bits == static_cast<std::uint64_t>(muc::host_target().pointer_bits));
  }
}

MU_TEST(directive_layout, rejects_unsupported_generic_uses) {
  Probe probe(
      "struct Box<T> { T v; }\n"
      "struct Bad<T> { Bad<T> v; }\n");
  const auto named = [](std::string name) {
    muc::DirectiveTypeRef ref;
    ref.name = std::move(name);
    return ref;
  };
  const auto generic = [](std::string name, std::vector<muc::DirectiveTypeRef> args) {
    muc::DirectiveTypeRef ref;
    ref.name = std::move(name);
    ref.type_args = std::move(args);
    return ref;
  };
  CHECK(!probe.layout_ref(named("Box")).has_value());  // bare template name
  CHECK(!probe.layout_ref(generic("Box", {named("int"), named("long")})).has_value());
  CHECK(!probe.layout_ref(generic("Box", {named("Missing")})).has_value());
  CHECK(!probe.layout_ref(generic("Bad", {named("int")})).has_value());  // by-value recursion
}

MU_TEST(directive_layout, rejects_value_parameter_templates) {
  Probe probe("struct Buf<N: isize> { int x; }\n");
  muc::DirectiveTypeRef ref;
  ref.name = "Buf";
  muc::DirectiveTypeRef argument;
  argument.name = "int";
  ref.type_args.push_back(argument);
  CHECK(!probe.layout_ref(std::move(ref)).has_value());
}