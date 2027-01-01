// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      unit tests for HIR building, verification, and printing
// not:       parsing, MIR, or codegen
// pass:      tests
// concept:   HIR

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "base/string_interner.hpp"
#include "config/target_info.hpp"
#include "diag/diagnostic_sink.hpp"
#include "hir/hir_builder.hpp"
#include "hir/hir_printer.hpp"
#include "hir/hir_verify.hpp"
#include "source/source_manager.hpp"
#include "syntax/ast/ast.hpp"
#include "syntax/lex/lexer.hpp"
#include "syntax/parse/parser.hpp"
#include "string_test_prelude.hpp"
#include "test_framework.hpp"
#include "types/type_table.hpp"

namespace {

struct Lowered {
  muc::SourceManager sources;
  muc::DiagnosticSink diag;
  muc::StringInterner interner;
  muc::TargetInfo target;
  muc::TypeTable types;
  muc::FileId file;
  muc::TokenStream tokens;
  muc::ast::Program program;
  muc::hir::HirUnit unit;

  explicit Lowered(std::string text, std::optional<muc::TargetInfo> requested_target = std::nullopt)
      : target(requested_target ? std::move(*requested_target) : muc::host_target()),
        types(target) {
    if (muctest::needs_string_prelude(text)) {
      text = std::string(muctest::kStringPrelude) + text;
    }
    file = sources.add_file("test.mu", std::move(text));
    tokens = muc::Lexer(sources, file, diag).tokenize();
    muc::Parser parser(tokens, sources, interner, diag);
    program = parser.parse_program();
    muc::HirBuilder builder(program, sources, interner, types, diag);
    unit = builder.build();
  }

  [[nodiscard]] bool reports(muc::DiagId id) const {
    for (const muc::Diagnostic& diagnostic : diag.diagnostics()) {
      if (diagnostic.id == id) return true;
    }
    return false;
  }

  [[nodiscard]] std::string_view name(muc::InternedString id) const {
    return interner.view(id);
  }

  [[nodiscard]] const muc::hir::HirFunction& function(std::size_t index = 0) const {
    return unit.function(muc::FuncId{static_cast<std::uint32_t>(index)});
  }

  [[nodiscard]] const muc::hir::HirReturn& first_return(std::size_t function_index = 0) const {
    const auto& block = std::get<muc::hir::HirBlock>(unit.stmt(function(function_index).body).data);
    return std::get<muc::hir::HirReturn>(unit.stmt(block.stmts.front()).data);
  }

  [[nodiscard]] std::optional<std::string> verify() const { return muc::verify_hir(unit, types); }

  [[nodiscard]] std::string dump() const { return muc::print_hir(unit, types, interner); }
};

struct MultiLowered {
  muc::SourceManager sources;
  muc::DiagnosticSink diag;
  muc::StringInterner interner;
  muc::TargetInfo target;
  muc::TypeTable types;
  muc::ast::Program first;
  muc::ast::Program second;
  muc::hir::HirUnit unit;

  MultiLowered(std::string first_text, std::string second_text, bool use_first_in_second,
               std::vector<std::uint32_t> lazy_bodies_units = {})
      : target(muc::host_target()), types(target) {
    first = parse("a.mu", std::move(first_text));
    second = parse("b.mu", std::move(second_text));
    std::vector<const muc::ast::Program*> programs{&first, &second};
    std::vector<std::vector<std::size_t>> uses;
    uses.push_back({});
    uses.push_back(use_first_in_second ? std::vector<std::size_t>{0}
                                       : std::vector<std::size_t>{});
    muc::HirBuilder builder(programs, uses, sources, interner, types, diag, false, 256,
                            lazy_bodies_units);
    unit = builder.build();
  }

  [[nodiscard]] bool reports(muc::DiagId id) const {
    for (const muc::Diagnostic& diagnostic : diag.diagnostics()) {
      if (diagnostic.id == id) return true;
    }
    return false;
  }

  [[nodiscard]] std::optional<std::string> verify() const {
    return muc::verify_hir(unit, types);
  }

 private:
  muc::ast::Program parse(const char* path, std::string text) {
    const muc::FileId file = sources.add_file(path, std::move(text));
    muc::TokenStream tokens = muc::Lexer(sources, file, diag).tokenize();
    muc::Parser parser(tokens, sources, interner, diag);
    return parser.parse_program();
  }
};

const muc::hir::HirFunction* find_function(const MultiLowered& lowered,
                                           std::string_view name) {
  for (std::size_t i = 0; i < lowered.unit.function_count(); ++i) {
    const muc::hir::HirFunction& function =
        lowered.unit.function(muc::FuncId{static_cast<std::uint32_t>(i)});
    if (lowered.interner.view(function.name) == name) return &function;
  }
  return nullptr;
}

}  // namespace

MU_TEST(hir, lowers_minimal_main) {
  Lowered lowered("int main() { return 0; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK_EQ(lowered.unit.function_count(), 1u);

  const muc::hir::HirFunction& main_fn = lowered.function();
  CHECK_EQ(lowered.name(main_fn.name), std::string_view("main"));
  CHECK(main_fn.return_type == lowered.types.int_type());
  CHECK(main_fn.body.valid());

  const muc::hir::HirReturn& ret = lowered.first_return();
  CHECK(ret.value.valid());
  CHECK(lowered.unit.expr(ret.value).type == lowered.types.int_type());
  const auto* literal = std::get_if<muc::hir::HirIntLiteral>(&lowered.unit.expr(ret.value).data);
  CHECK(literal != nullptr);
  if (literal != nullptr) CHECK_EQ(literal->value, 0u);

  CHECK(!lowered.verify().has_value());
  const std::string dump = lowered.dump();
  CHECK(dump.find("fn main() -> int") != std::string::npos);
  CHECK(dump.find("(int 0 : int)") != std::string::npos);
}

MU_TEST(hir, types_operands_and_params) {
  Lowered lowered("int add(int a, int b) { return a + b; }\n");
  CHECK(!lowered.diag.has_errors());
  const muc::hir::HirFunction& function = lowered.function();
  CHECK_EQ(function.params.size(), 2u);
  CHECK(function.locals[function.params[0].value()].type == lowered.types.int_type());

  const muc::hir::HirReturn& ret = lowered.first_return();
  CHECK(lowered.unit.expr(ret.value).type == lowered.types.int_type());
  const auto* binary = std::get_if<muc::hir::HirBinary>(&lowered.unit.expr(ret.value).data);
  CHECK(binary != nullptr);
  if (binary != nullptr) {
    CHECK(binary->op == muc::BinaryOp::Add);
    CHECK(lowered.unit.expr(binary->lhs).type == lowered.types.int_type());
    CHECK(lowered.unit.expr(binary->rhs).type == lowered.types.int_type());
  }
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, literal_adapts_to_the_expected_type) {
  Lowered lowered("long f() { return 1; }\n");
  CHECK(!lowered.diag.has_errors());
  const muc::hir::HirReturn& ret = lowered.first_return();
  CHECK(lowered.unit.expr(ret.value).type == lowered.types.long_type());
  // Adaptation types the literal directly; no conversion node is needed.
  CHECK(std::holds_alternative<muc::hir::HirIntLiteral>(lowered.unit.expr(ret.value).data));
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, identifier_widening_inserts_an_explicit_convert) {
  Lowered lowered("long f(int x) { return x; }\n");
  CHECK(!lowered.diag.has_errors());
  const muc::hir::HirReturn& ret = lowered.first_return();
  CHECK(lowered.unit.expr(ret.value).type == lowered.types.long_type());
  const auto* convert = std::get_if<muc::hir::HirConvert>(&lowered.unit.expr(ret.value).data);
  CHECK(convert != nullptr);
  if (convert != nullptr) {
    CHECK(lowered.unit.expr(convert->value).type == lowered.types.int_type());
  }
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("(convert") != std::string::npos);
}

MU_TEST(hir, null_adapts_to_a_pointer_return_type) {
  Lowered lowered("int* f() { return null; }\n");
  CHECK(!lowered.diag.has_errors());
  const muc::hir::HirFunction& function = lowered.function();
  CHECK(lowered.types.is_pointer(function.return_type));
  const muc::hir::HirReturn& ret = lowered.first_return();
  CHECK(lowered.unit.expr(ret.value).type == function.return_type);
  CHECK(std::holds_alternative<muc::hir::HirNullLiteral>(lowered.unit.expr(ret.value).data));
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, bool_logic_and_not) {
  Lowered lowered("bool f(bool a, bool b) { return not a and b; }\n");
  CHECK(!lowered.diag.has_errors());
  const muc::hir::HirReturn& ret = lowered.first_return();
  const auto* binary = std::get_if<muc::hir::HirBinary>(&lowered.unit.expr(ret.value).data);
  CHECK(binary != nullptr);
  if (binary != nullptr) {
    CHECK(binary->op == muc::BinaryOp::LogicalAnd);
    CHECK(std::holds_alternative<muc::hir::HirUnary>(lowered.unit.expr(binary->lhs).data));
  }
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, call_to_a_later_declaration_resolves) {
  Lowered lowered("int f() { return g(1); } int g(int a) { return a; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK_EQ(lowered.unit.function_count(), 2u);
  CHECK(lowered.function(0).body.valid());
  CHECK(lowered.function(1).body.valid());

  const muc::hir::HirReturn& ret = lowered.first_return(0);
  const auto* call = std::get_if<muc::hir::HirCall>(&lowered.unit.expr(ret.value).data);
  CHECK(call != nullptr);
  if (call != nullptr) {
    CHECK_EQ(lowered.name(lowered.unit.function(call->callee).name), std::string_view("g"));
    CHECK_EQ(call->args.size(), 1u);
  }
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, reports_return_and_type_errors) {
  CHECK(Lowered("void f() { return 1; }\n").reports(muc::DiagId::SemaReturnType));
  CHECK(Lowered("int f() { return; }\n").reports(muc::DiagId::SemaReturnType));
  CHECK(Lowered("int f() { return true; }\n").reports(muc::DiagId::SemaTypeMismatch));
  CHECK(Lowered("int f() { return a + 1; }\n").reports(muc::DiagId::SemaUnknownName));
}

MU_TEST(hir, reports_declaration_errors) {
  CHECK(Lowered("Foo f() { return 0; }\n").reports(muc::DiagId::SemaUnknownType));
  CHECK(Lowered("int f() { return 0; }\nint f() { return 1; }\n")
            .reports(muc::DiagId::SemaDuplicateName));
  CHECK(Lowered("int f() { int x = 1; int x = 2; return x; }\n")
            .reports(muc::DiagId::SemaDuplicateName));
  CHECK(Lowered("int f() { int x; return x; }\n")
            .reports(muc::DiagId::SemaMissingInitializer));
}

MU_TEST(hir, reports_call_and_unsupported_errors) {
  CHECK(Lowered("int g(int a) { return a; }\nint f() { return g(); }\n")
            .reports(muc::DiagId::SemaArgumentCount));
  CHECK(Lowered(std::string(muctest::kStringPrelude) +
                "int f() { return \"text\"; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
  CHECK(Lowered("int f() { return g(); }\n").reports(muc::DiagId::SemaUnknownName));
}

MU_TEST(hir, lowers_if_while_and_assignment) {
  Lowered lowered(
      "int f(int n) {\n"
      "    int s = 0;\n"
      "    int i = 0;\n"
      "    while (i < n) { s += i; i = i + 1; }\n"
      "    if (s > 3) { return s; } else { return 0; }\n"
      "}\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  const std::string dump = lowered.dump();
  CHECK(dump.find("while") != std::string::npos);
  CHECK(dump.find("if") != std::string::npos);
}

MU_TEST(hir, rejects_a_missing_return_path) {
  CHECK(Lowered("int f(bool c) { if (c) { return 1; } }\n")
            .reports(muc::DiagId::SemaReturnType));
}

MU_TEST(hir, rejects_assignment_to_a_const_local) {
  CHECK(Lowered("int f() { const int x = 1; x = 2; return x; }\n")
            .reports(muc::DiagId::SemaConstAssignment));
}

MU_TEST(hir, rejects_a_non_bool_condition) {
  CHECK(Lowered("int f(int x) { if (x) { return 1; } return 0; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
}

MU_TEST(hir, lowers_explicit_casts) {
  Lowered lowered("int f(long x) { return x as int; }\n");
  CHECK(!lowered.diag.has_errors());
  const muc::hir::HirReturn& ret = lowered.first_return();
  CHECK(lowered.unit.expr(ret.value).type == lowered.types.int_type());
  CHECK(std::holds_alternative<muc::hir::HirCast>(lowered.unit.expr(ret.value).data));
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("(cast") != std::string::npos);
}

MU_TEST(hir, rejects_invalid_casts) {
  CHECK(Lowered("int f(bool b) { return b as int; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
}

MU_TEST(hir, lowers_for_break_continue) {
  Lowered lowered(
      "int f(int n) {\n"
      "    int s = 0;\n"
      "    for (int i = 0; i < n; i = i + 1) {\n"
      "        if (i > 8) { break; }\n"
      "        if (i % 2 == 0) { continue; }\n"
      "        s = s + i;\n"
      "    }\n"
      "    return s;\n"
      "}\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  const std::string dump = lowered.dump();
  CHECK(dump.find("for") != std::string::npos);
  CHECK(dump.find("break") != std::string::npos);
  CHECK(dump.find("continue") != std::string::npos);
}

MU_TEST(hir, rejects_loop_control_outside_a_loop) {
  CHECK(Lowered("int f() { break; return 0; }\n").reports(muc::DiagId::SemaLoopControl));
  CHECK(Lowered("int f() { continue; return 0; }\n").reports(muc::DiagId::SemaLoopControl));
}

MU_TEST(hir, lowers_array_literals_and_indexing) {
  Lowered lowered("int f() { int[3] a = [1, 2, 3]; return a[1]; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  const std::string dump = lowered.dump();
  CHECK(dump.find("(array") != std::string::npos);
  CHECK(dump.find("a[") != std::string::npos);
}

MU_TEST(hir, rejects_bad_array_access) {
  CHECK(Lowered("int f() { int[2] a = [1, 2, 3]; return 0; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
  CHECK(Lowered("int f() { int x = 1; return x[0]; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
  CHECK(Lowered("int f() { int[2] a = [1, 2]; uint i = 0; return a[i]; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
}

MU_TEST(hir, evaluates_sizeof_and_alignof) {
  Lowered lowered(
      "isize f() { return sizeof(int) + sizeof(long) + sizeof(int[3]) + alignof(long); }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  // 4 + 8 + 12 + 8 folded into the literal leaves of the additions.
  const std::string dump = lowered.dump();
  CHECK(dump.find("(int 4 : isize)") != std::string::npos);
  CHECK(dump.find("(int 8 : isize)") != std::string::npos);
  CHECK(dump.find("(int 12 : isize)") != std::string::npos);
}

MU_TEST(hir, rejects_sizeof_void) {
  CHECK(Lowered("isize f() { return sizeof(void); }\n").reports(muc::DiagId::SemaVoidValue));
}

MU_TEST(hir, accepts_builtin_type_names_in_sizeof) {
  Lowered lowered(
      "int main() { return (sizeof(String) + sizeof(IndexException) + sizeof(Exception)) as int; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_address_deref_and_unsafe) {
  Lowered lowered(
      "int f() { int x = 7; int* p = &x; // SAFETY: x is alive here\n"
      " unsafe { return *p; } }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  const std::string dump = lowered.dump();
  CHECK(dump.find("(addr") != std::string::npos);
  CHECK(dump.find("(deref") != std::string::npos);
  CHECK(dump.find("unsafe") != std::string::npos);
}

MU_TEST(hir, rejects_unsafe_and_safety_violations) {
  CHECK(Lowered("int f() { int x = 1; int* p = &x; return *p; }\n")
            .reports(muc::DiagId::PointerExplosionUnsafe));
  CHECK(Lowered("int f() { int x = 1; int* p = &x; unsafe { return *p; } }\n")
            .reports(muc::DiagId::UnsafeSafetyCommentMissing));
  CHECK(Lowered("int f() { int x = 1; int* p = &x; // SAFETY:\n"
                " unsafe { return *p; } }\n")
            .reports(muc::DiagId::UnsafeSafetyCommentEmpty));
}

MU_TEST(hir, lowers_structs_fields_and_offsetof) {
  Lowered lowered(
      "struct Point { int x, y; }\n"
      "int f() { Point p = {1}; p.y = 2; return p.x + p.y + "
      "(offsetof(Point, y) as int) - 7; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  const std::string dump = lowered.dump();
  CHECK(dump.find("(struct [(int 1 : int), (zero : int)] : Point)") != std::string::npos);
  CHECK(dump.find("p.y") != std::string::npos);
}

MU_TEST(hir, rejects_bad_struct_declarations) {
  CHECK(Lowered("struct P { int x, x; }\nint f() { return 0; }\n")
            .reports(muc::DiagId::SemaDuplicateName));
  CHECK(Lowered("struct P { int x; }\nstruct P { int y; }\nint f() { return 0; }\n")
            .reports(muc::DiagId::SemaDuplicateName));
  CHECK(Lowered("struct P { int x; }\nint f() { P p = {1, 2}; return 0; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
  CHECK(Lowered("struct P { int x; }\nint f() { P p = {1}; return p.z; }\n")
            .reports(muc::DiagId::SemaUnknownName));
}

MU_TEST(hir, lowers_enum_constants_and_casts) {
  Lowered lowered(
      "enum Color { Red, Green = 3, Blue }\n"
      "int f() { Color c = Color.Green; Color e = 3 as Color; "
      "int t = if c == e { c as int } else { 0 }; "
      "return t + (Color.Blue as int) - 7; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  const std::string dump = lowered.dump();
  CHECK(dump.find("(int 3 : Color)") != std::string::npos);
  CHECK(dump.find("(cast") != std::string::npos);
}

MU_TEST(hir, rejects_bad_enums) {
  CHECK(Lowered("enum E { A, A }\nint f() { return 0; }\n")
            .reports(muc::DiagId::SemaDuplicateName));
  CHECK(Lowered("enum E { A }\nint f() { return E.B; }\n")
            .reports(muc::DiagId::SemaUnknownName));
  CHECK(Lowered("enum E { A = 2147483648 }\nint f() { return 0; }\n")
            .reports(muc::DiagId::EnumValue));
}

MU_TEST(hir, lowers_exhaustive_enum_match) {
  Lowered lowered(
      "enum Color { Red, Green, Blue }\n"
      "int f(Color c) { match c { Color.Red: { return 1; } Color.Green: { return 2; } "
      "Color.Blue: { return 3; } } }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("unreachable") != std::string::npos);
}

MU_TEST(hir, lowers_int_match_with_wildcard) {
  Lowered lowered(
      "int f(int x) { match x { 0: { return 10; } _: { return 12; } } }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, rejects_bad_matches) {
  CHECK(Lowered(
            "enum C { A, B }\nint f(C c) { match c { C.A: { return 1; } } }\n")
            .reports(muc::DiagId::SemaNonExhaustive));
  CHECK(Lowered("int f(int x) { match x { 0: { return 1; } } }\n")
            .reports(muc::DiagId::MatchOpenNoElse));
  CHECK(Lowered(
            "enum C { A }\nint f(C c) { match c { C.A: { return 1; } C.A: { return 2; } } }\n")
            .reports(muc::DiagId::SemaDuplicateName));
  CHECK(Lowered("int f(int x) { match x { _: { return 1; } 0: { return 2; } } }\n")
            .reports(muc::DiagId::MatchArmPosition));
}

MU_TEST(hir, lowers_methods_this_and_calls) {
  Lowered lowered(
      "struct Point { int x, y; int sum() const { return x + y; } "
      "void bump() { x = x + 1; } int first() { return this.x; } }\n"
      "int f() { Point p = {1, 2}; p.bump(); return p.sum() + p.first() - 7; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  const std::string dump = lowered.dump();
  CHECK(dump.find("Point.sum") != std::string::npos);
  CHECK(dump.find("this.*") != std::string::npos);
}

MU_TEST(hir, rejects_bad_methods) {
  CHECK(Lowered("struct P { int x; }\nint f() { P p = {1}; return p.nope(); }\n")
            .reports(muc::DiagId::SemaUnknownName));
  CHECK(Lowered("struct P { int x; int m() { return 0; } int m() { return 1; } }\n"
                "int f() { return 0; }\n")
            .reports(muc::DiagId::SemaDuplicateName));
  CHECK(Lowered("struct P { int x; int m() { return z; } }\nint f() { return 0; }\n")
            .reports(muc::DiagId::SemaUnknownName));
}

MU_TEST(hir, lowers_constructors_and_aggregate_construction) {
  Lowered lowered(
      "struct Point { int x, y; Point(int a, int b) { x = a; y = b; } "
      "int sum() const { return x + y; } }\n"
      "struct Pair { int a, b; }\n"
      "int f() { Point p = Point(4, 5); Pair q = Pair(1); "
      "return p.sum() + q.a + q.b - 10; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  const std::string dump = lowered.dump();
  CHECK(dump.find("Point.__ctor") != std::string::npos);
  CHECK(dump.find("(construct") != std::string::npos);
}

MU_TEST(hir, rejects_bad_constructors) {
  CHECK(Lowered("struct P { int x; P() { } P() { } }\nint f() { return 0; }\n")
            .reports(muc::DiagId::SemaDuplicateName));
  CHECK(Lowered("struct P { int x; P(int v) { x = v; } }\n"
                "int f() { P p = P(1, 2); return 0; }\n")
            .reports(muc::DiagId::SemaArgumentCount));
}

MU_TEST(hir, lowers_for_in_with_loop_scoped_bindings) {
  Lowered lowered(
      "int f() { int[3] a = [1, 2, 3]; int s = 0; "
      "for i, v in a step 2 { s = s + v + (i as int); } "
      "for v in a { s = s + v; } return s; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("$iter") != std::string::npos);
}

MU_TEST(hir, infers_generic_lambda_return_types) {
  Lowered good(
      "U apply<T, U>(T value, (T) => U f) { return f(value); }\n"
      "int main() { Option<int> a = apply(1, lambda (int x) => Some(x + 1)); "
      "Result<int, int> b = apply(2, lambda (int x) => Ok(x + 1)); return 0; }\n");
  CHECK(!good.diag.has_errors());
  CHECK(!good.verify().has_value());
  CHECK(Lowered("U apply<T, U>(T value, (T) => U f) { return f(value); }\n"
                "int main() { auto r = apply(1, lambda (int x) => None); return 0; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
}

MU_TEST(hir, scopes_for_in_body_locals) {
  Lowered good(
      "int f() { int outer = 0; int[2] a = [1, 2]; "
      "for x in a { int outer = x; int tmp = x; outer = outer + tmp; } "
      "for x in a { int tmp = x + 1; outer = outer + tmp; } return outer; }\n");
  CHECK(!good.diag.has_errors());
  CHECK(!good.verify().has_value());
  CHECK(Lowered("int f() { int[2] a = [1, 2]; for x in a { int item = x; } "
                "return item; }\n")
            .reports(muc::DiagId::SemaUnknownName));
}

MU_TEST(hir, rejects_for_in_over_a_non_array) {
  CHECK(Lowered("int f() { int x = 1; for v in x { } return 0; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
}

MU_TEST(hir, enforces_const_methods) {
  Lowered valid(
      "struct P { int x; void set(int v) { x = v; } int get() const { return x; } "
      "int twice() const { return get() + get(); } }\n"
      "int f() { P p = {1}; p.set(2); return p.twice(); }\n");
  CHECK(!valid.diag.has_errors());
  CHECK(!valid.verify().has_value());

  CHECK(Lowered("struct P { int x; int bad() const { x = 1; return x; } }\n"
                "int f() { return 0; }\n")
            .reports(muc::DiagId::SemaConstMethod));
  CHECK(Lowered("struct P { int x; void set(int v) { x = v; } void bad() const { set(1); } }\n"
                "int f() { return 0; }\n")
            .reports(muc::DiagId::SemaConstMethod));
}

MU_TEST(hir, enforces_private_members) {
  Lowered valid(
      "struct C { private: int v; public: C(int x) { v = x; } "
      "int get() const { return v; } }\n"
      "int f() { C c = C(3); return c.get(); }\n");
  CHECK(!valid.diag.has_errors());
  CHECK(!valid.verify().has_value());

  CHECK(Lowered("struct C { private: int v; public: C(int x) { v = x; } }\n"
                "int f() { C c = C(3); return c.v; }\n")
            .reports(muc::DiagId::SemaPrivateAccess));
  CHECK(Lowered("struct C { private: int v; int secret() const { return v; } }\n"
                "int f() { C c = {1}; return c.secret(); }\n")
            .reports(muc::DiagId::SemaPrivateAccess));
  CHECK(Lowered("struct C { private: int v; C(int x) { v = x; } }\n"
                "int f() { C c = C(3); return 0; }\n")
            .reports(muc::DiagId::SemaPrivateAccess));
  CHECK(Lowered("struct C { private: int v; }\nint f() { C c = {1}; return 0; }\n")
            .reports(muc::DiagId::SemaPrivateAccess));
}

MU_TEST(hir, lowers_pointer_member_access_and_indexing) {
  Lowered lowered(
      "struct P { int x, y; int sum() const { return x + y; } }\n"
      "int f() { P p = {3, 4}; P* q = &p; // SAFETY: q points at p\n"
      " unsafe { q->x = q->x + 1; return q->sum() + q[0].y - 12; } }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  const std::string dump = lowered.dump();
  CHECK(dump.find("q.*.x") != std::string::npos);
  CHECK(dump.find("q[") != std::string::npos);
}

MU_TEST(hir, rejects_pointer_index_outside_unsafe) {
  CHECK(Lowered("struct P { int x; }\nint f() { P p = {1}; P* q = &p; return q[0].x; }\n")
            .reports(muc::DiagId::PointerExplosionUnsafe));
}

MU_TEST(hir, lowers_deref_assignment_and_multi_level_pointers) {
  Lowered lowered(
      "int f() { int x = 1; int* p = &x; int** pp = &p; // SAFETY: p and pp are live\n"
      " unsafe { *p = 5; **pp = *p + 1; return x - 6; } }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  const std::string dump = lowered.dump();
  CHECK(dump.find("p.* =") != std::string::npos);
  CHECK(dump.find("pp.*.* =") != std::string::npos);
}

MU_TEST(hir, rejects_deref_assignment_outside_unsafe) {
  CHECK(Lowered("int f() { int x = 1; int* p = &x; *p = 2; return x; }\n")
            .reports(muc::DiagId::PointerExplosionUnsafe));
}

MU_TEST(hir, lowers_pointer_arithmetic) {
  Lowered lowered(
      "int f() { int[4] a = [10, 20, 30, 40]; int* p = &a[1]; // SAFETY: p is in bounds\n"
      " unsafe { int* q = p + 1; int* r = q - 1; return *r + *q - 50; } }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, rejects_pointer_arithmetic_outside_unsafe) {
  CHECK(Lowered("int f() { int[4] a = [1, 2, 3, 4]; int* p = &a[0]; "
                "int* q = p + 1; return 0; }\n")
            .reports(muc::DiagId::PointerExplosionUnsafe));
}

MU_TEST(hir, enforces_cross_unit_visibility) {
  MultiLowered used("int visible() { return 2; }\n",
                    "int main() { return visible(); }\n", true);
  CHECK(!used.diag.has_errors());
  CHECK(!used.verify().has_value());

  MultiLowered unused("int visible() { return 2; }\n",
                      "int main() { return visible(); }\n", false);
  CHECK(unused.reports(muc::DiagId::SemaUnknownName));

  MultiLowered priv("private int secret() { return 1; }\nint visible() { return 2; }\n",
                    "int main() { return secret(); }\n", true);
  CHECK(priv.reports(muc::DiagId::SemaUnknownName));
}

MU_TEST(hir, enforces_cross_unit_duplicate_rules) {
  // Same-signature Mulan functions in different units are separate scopes (S15.5.R01);
  // only same-unit duplicates are rejected. Unqualified calls become ambiguous at use.
  MultiLowered cross_unit("int f() { return 1; }\n", "int f() { return 2; }\n", true);
  CHECK(!cross_unit.reports(muc::DiagId::SemaDuplicateName));
  CHECK(!cross_unit.verify().has_value());
  CHECK(Lowered("int f() { return 1; }\nint f() { return 2; }\n")
            .reports(muc::DiagId::SemaDuplicateName));

  MultiLowered private_ok("private int f() { return 1; }\n",
                          "private int f() { return 2; }\n", true);
  CHECK(!private_ok.reports(muc::DiagId::SemaDuplicateName));
  CHECK(!private_ok.verify().has_value());

  MultiLowered hidden("private struct Hidden { int x; }\n",
                      "int main() { Hidden h = {1}; return 0; }\n", true);
  CHECK(hidden.reports(muc::DiagId::SemaUnknownType));
}

MU_TEST(hir, builds_lazy_unit_bodies_only_when_referenced) {
  MultiLowered lowered("int used() { return 1; }\n"
                       "int unused() { return 2; }\n",
                       "int main() { return used(); }\n", true, std::vector<std::uint32_t>{0});
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  const muc::hir::HirFunction* used = find_function(lowered, "used");
  const muc::hir::HirFunction* unused = find_function(lowered, "unused");
  const muc::hir::HirFunction* main = find_function(lowered, "main");
  CHECK(used != nullptr);
  CHECK(unused != nullptr);
  CHECK(main != nullptr);
  if (used != nullptr) CHECK(used->body.valid());
  if (unused != nullptr) CHECK(!unused->body.valid());
  if (main != nullptr) CHECK(main->body.valid());
}

MU_TEST(hir, requires_unsafe_for_arrow_pointer_access) {
  CHECK(Lowered("struct P { int x; }\n"
                "int f(P* p) { return p->x; }\n")
            .reports(muc::DiagId::PointerExplosionUnsafe));

  Lowered ok("struct P { int x; }\n"
             "int f(P* p) {\n"
             "    // SAFETY: the caller passes a live P.\n"
             "    unsafe { return p->x; }\n"
             "}\n");
  CHECK(!ok.diag.has_errors());
  CHECK(!ok.verify().has_value());
}

MU_TEST(hir, requires_unsafe_for_an_unaligned_ref_argument) {
  CHECK(Lowered("packed struct P { byte tag; int value; }\n"
                "void bump(ref int v) { v += 1; }\n"
                "int main() { P p = {}; bump(p.value); return 0; }\n")
            .reports(muc::DiagId::PackedRef));

  Lowered ok("packed struct P { byte tag; int value; }\n"
             "void bump(ref int v) { v += 1; }\n"
             "int main() {\n"
             "    P p = {};\n"
             "    // SAFETY: the packed field is accessed as an unaligned int.\n"
             "    unsafe { bump(p.value); }\n"
             "    return 0;\n"
             "}\n");
  CHECK(!ok.diag.has_errors());
  CHECK(!ok.verify().has_value());
}

MU_TEST(hir, requires_unsafe_for_an_unaligned_method_receiver) {
  CHECK(Lowered("struct Inner { int x; int get() { return x; } }\n"
                "packed struct P { byte tag; Inner inner; }\n"
                "int main() { P p = {}; return p.inner.get(); }\n")
            .reports(muc::DiagId::PackedRef));

  Lowered ok("struct Inner { int x; int get() { return x; } }\n"
             "packed struct P { byte tag; Inner inner; }\n"
             "int main() {\n"
             "    P p = {};\n"
             "    // SAFETY: the packed receiver is accessed as unaligned storage.\n"
             "    unsafe { return p.inner.get(); }\n"
             "}\n");
  CHECK(!ok.diag.has_errors());
  CHECK(!ok.verify().has_value());
}

MU_TEST(hir, requires_unsafe_for_a_method_call_through_a_pointer) {
  CHECK(Lowered("struct P { int x; int get() { return x; } }\n"
                "int f(P* p) { return p->get(); }\n")
            .reports(muc::DiagId::SemaUnsafeRequired));

  Lowered ok("struct P { int x; int get() { return x; } }\n"
             "int f(P* p) {\n"
             "    // SAFETY: the caller passes a live P.\n"
             "    unsafe { return p->get(); }\n"
             "}\n");
  CHECK(!ok.diag.has_errors());
  CHECK(!ok.verify().has_value());
}

MU_TEST(hir, builds_lazy_bodies_to_a_fixpoint) {
  MultiLowered lowered("int inner() { return 3; }\n"
                       "int outer() { return inner(); }\n"
                       "int never() { return 4; }\n",
                       "int main() { return outer(); }\n", true, std::vector<std::uint32_t>{0});
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  const muc::hir::HirFunction* inner = find_function(lowered, "inner");
  const muc::hir::HirFunction* outer = find_function(lowered, "outer");
  const muc::hir::HirFunction* never = find_function(lowered, "never");
  CHECK(inner != nullptr);
  CHECK(outer != nullptr);
  CHECK(never != nullptr);
  if (inner != nullptr) CHECK(inner->body.valid());
  if (outer != nullptr) CHECK(outer->body.valid());
  if (never != nullptr) CHECK(!never->body.valid());
}

MU_TEST(hir, lowers_unions) {
  Lowered lowered(
      "union U { int i; float f; }\n"
      "int f() { U u = {7}; int a = u.i; u.f = 1.5; float g = u.f; "
      "return a - 7 + (sizeof(U) as int) - 4 + (offsetof(U, f) as int); }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("(union") != std::string::npos);
}

MU_TEST(hir, lowers_generic_unions) {
  Lowered lowered(
      "union Slot<T> { T value; byte[8] raw; }\n"
      "union Bytes<N: isize> { byte[N] raw; int word; }\n"
      "int f() { Slot<int> a = { value = 7 }; Bytes<8> b = {}; "
      "return a.value + (sizeof(Slot<int>) as int) + (sizeof(Bytes<8>) as int); }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  // packed_safe is checked after substituting the type arguments.
  CHECK(Lowered("union Slot<T> { T value; }\n"
                "int f() { Slot<int[]> s = {}; return 0; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
}

MU_TEST(hir, rejects_const_union_members) {
  CHECK(Lowered("union U { int i; const int c; }\n"
                "int f() { return 0; }\n")
            .reports(muc::DiagId::SemaUnsupported));
  CHECK(Lowered("union Slot<T> { T value; }\n"
                "int f() { Slot<const int> s = {}; return 0; }\n")
            .reports(muc::DiagId::SemaUnsupported));
}

MU_TEST(hir, union_member_reads_follow_validity_rules) {
  CHECK(Lowered(
            "union B { bool b; int i; }\n"
            "int f() { B x = {true}; return if x.b { 1 } else { 0 }; }\n")
            .reports(muc::DiagId::UnionReadUnsafe));

  Lowered ok(
      "union B { bool b; int i; }\n"
      "int f() { B x = {true}; // SAFETY: b was written as a bool\n"
      " unsafe { return if x.b { 1 } else { 0 }; } }\n");
  CHECK(!ok.diag.has_errors());
  CHECK(!ok.verify().has_value());

  // Function pointers can also hold invalid bit patterns; reads require unsafe.
  CHECK(Lowered(
            "type Op = (int) => int;\n"
            "union F { Op f; int i; }\n"
            "int g() { F x = {}; Op op = x.f; return 0; }\n")
            .reports(muc::DiagId::UnionReadUnsafe));

  Lowered fn_ok(
      "type Op = (int) => int;\n"
      "union F { Op f; int i; }\n"
      "int g() { F x = {}; // SAFETY: f was zero-initialized to null\n"
      " unsafe { Op op = x.f; return 0; } }\n");
  CHECK(!fn_ok.diag.has_errors());
  CHECK(!fn_ok.verify().has_value());

  // The same validity rule applies to every read-equivalent path: indexing,
  // iteration, move, compound assignment, and method/function-value receivers.
  CHECK(Lowered(
            "union B { bool[4] bs; int i; }\n"
            "int f() { B x = {}; return if x.bs[0] { 1 } else { 0 }; }\n")
            .reports(muc::DiagId::UnionReadUnsafe));
  CHECK(Lowered(
            "union B { bool[4] bs; int i; }\n"
            "int f() { B x = {}; for b in x.bs { return 1; } return 0; }\n")
            .reports(muc::DiagId::UnionReadUnsafe));
  CHECK(Lowered(
            "union B { bool b; int i; }\n"
            "int f() { B x = {}; bool y = move x.b; return 0; }\n")
            .reports(muc::DiagId::UnionReadUnsafe));
  CHECK(Lowered(
            "union P { int* p; int i; }\n"
            "int f() { P x = {}; x.p += 1; return 0; }\n")
            .reports(muc::DiagId::UnionReadUnsafe));
  CHECK(Lowered(
            "struct M { bool b; int get() const { return 1; } }\n"
            "union U { M m; int i; }\n"
            "int f() { U x = {}; return x.m.get(); }\n")
            .reports(muc::DiagId::UnionReadUnsafe));
  CHECK(Lowered(
            "type Op = (int) => int;\n"
            "int inc(int v) { return v + 1; }\n"
            "union F { Op f; int i; }\n"
            "int g() { F x = { f = inc }; return x.f(1); }\n")
            .reports(muc::DiagId::UnionReadUnsafe));

  Lowered paths_ok(
      "union B { bool[4] bs; int i; }\n"
      "int f() { B x = {}; // SAFETY: zeroed storage is a valid bool[4]\n"
      " unsafe { int n = 0; for b in x.bs { if b { n += 1; } }\n"
      "   bool y = move x.bs[0]; if y { n += 1; } return n; } }\n");
  CHECK(!paths_ok.diag.has_errors());
  CHECK(!paths_ok.verify().has_value());

  Lowered method_ok(
      "struct M { bool b; int get() const { return 1; } }\n"
      "union U { M m; int i; }\n"
      "int f() { U x = {}; // SAFETY: m is zero-initialized storage\n"
      " unsafe { return x.m.get(); } }\n");
  CHECK(!method_ok.diag.has_errors());
  CHECK(!method_ok.verify().has_value());

  Lowered call_ok(
      "type Op = (int) => int;\n"
      "int inc(int v) { return v + 1; }\n"
      "union F { Op f; int i; }\n"
      "int g() { F x = { f = inc }; // SAFETY: f was initialized to inc\n"
      " unsafe { return x.f(1); } }\n");
  CHECK(!call_ok.diag.has_errors());
  CHECK(!call_ok.verify().has_value());
}

MU_TEST(hir, supports_union_pointer_member_access) {
  Lowered ok(
      "type Op = (int) => int;\n"
      "int inc(int v) { return v + 1; }\n"
      "union U { int i; Op f; }\n"
      "int g() { U x = {}; U* p = &x;"
      " // SAFETY: p points at the live local x\n"
      " unsafe { p->i = 3; p->f = inc; return p->i + p->f(1); } }\n");
  CHECK(!ok.diag.has_errors());
  CHECK(!ok.verify().has_value());
}

MU_TEST(hir, treats_unions_as_value_types) {
  Lowered zero(
      "union U { int i; float f; }\n"
      "int f() { U a = U(); return a.i; }\n");
  CHECK(!zero.diag.has_errors());
  CHECK(!zero.verify().has_value());

  Lowered generic(
      "union Slot<T> { T value; }\n"
      "void take<T>(T v) where T: is_value(T) & has_default(T) {}\n"
      "int f() { Slot<int> s = Slot<int>(); take(s); return s.value; }\n");
  CHECK(!generic.diag.has_errors());
  CHECK(!generic.verify().has_value());
}

MU_TEST(hir, lowers_union_construction_expressions) {
  Lowered ok(
      "union U { int i; float f; }\n"
      "int f() { U a = U(7); U b = U(f = 1.5); U c = U();"
      " int ok = if b.f == 1.5 { 1 } else { 0 }; "
      "return a.i + ok + c.i - 8; }\n");
  CHECK(!ok.diag.has_errors());
  CHECK(!ok.verify().has_value());

  Lowered generic(
      "union Slot<T> { T value; byte[8] raw; }\n"
      "int f() { Slot<int> s = Slot<int>(value = 5); return s.value - 5; }\n");
  CHECK(!generic.diag.has_errors());
  CHECK(!generic.verify().has_value());

  CHECK(Lowered("union U { int i; float f; }\n"
                "int f() { U u = U(1, 2); return u.i; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
  CHECK(Lowered("union U { int i; float f; }\n"
                "int f() { U u = U(nope = 1); return u.i; }\n")
            .reports(muc::DiagId::SemaUnknownName));
}

MU_TEST(hir, lowers_generic_struct_construction_expressions) {
  Lowered ok(
      "struct Box<T> { T value; }\n"
      "struct Pair<T> { T x; int y; }\n"
      "struct Wrapped<T> { T v; Wrapped(T a) { v = a; } }\n"
      "int f() { Box<int> a = Box<int>(value = 7);"
      " Pair<int> p = Pair<int>(y = 3, x = 4);"
      " Wrapped<int> w = Wrapped<int>(a = 5);"
      " return a.value + p.x + p.y + w.v - 19; }\n");
  CHECK(!ok.diag.has_errors());
  CHECK(!ok.verify().has_value());

  CHECK(Lowered("struct Pair<T> { T x; int y; }\n"
                "int f() { Pair<int> p = Pair<int>(x = 1); return p.y; }\n")
            .reports(muc::DiagId::NamedArgMismatch));
}

MU_TEST(hir, lowers_anonymous_union_layout_modifiers) {
  Lowered lowered(
      "struct P { packed union { byte b; int i; }; byte tail; }\n"
      "struct A { align(8) union { int i; }; byte tail; }\n"
      "struct G<N: isize> { align(N) union { byte[N] raw; int i; }; byte tail; }\n"
      "int f() { return (sizeof(P) as int) - 5 + (offsetof(P, tail) as int) - 4"
      " + (sizeof(A) as int) - 16 + (alignof(A) as int) - 8"
      " + (sizeof(G<16>) as int) - 32; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  Lowered rejected(
      "align(16) struct A { int x; }\n"
      "struct S { packed union { A a; int i; }; }\n"
      "int f() { return 0; }\n");
  CHECK(rejected.reports(muc::DiagId::SemaTypeMismatch));
}

MU_TEST(hir, rejects_union_default_member_initializers) {
  CHECK(Lowered("union U { int i = 5; }\nint f() { return 0; }\n")
            .reports(muc::DiagId::SemaUnsupported));
}

MU_TEST(hir, union_multi_member_initializers_do_not_emit_internal_errors) {
  Lowered lowered(
      "union U { int i; float f; }\n"
      "int f() { U u = { i = 1, f = 2 }; return u.i; }\n");
  CHECK(lowered.reports(muc::DiagId::SemaTypeMismatch));
  CHECK(!lowered.reports(muc::DiagId::InternalError));
}

MU_TEST(hir, promoted_members_conflict_with_methods) {
  CHECK(Lowered(
            "struct S { union { int x; }; int x() const { return 1; } }\n"
            "int f() { return 0; }\n")
            .reports(muc::DiagId::SemaDuplicateName));
  CHECK(Lowered(
            "struct S { union { int x; }; }\n"
            "extend S { int x() const { return 1; } }\n"
            "int f() { return 0; }\n")
            .reports(muc::DiagId::SemaDuplicateName));
}

MU_TEST(hir, promote_allows_shadowing_and_rejects_selection) {
  CHECK(!Lowered(
            "struct A { int x; int f() { return 1; } }\n"
            "struct W { A a; promote all a; int f() { return 2; } }\n"
            "int g() { W w = {}; return w.f() + w.a.f() + w.x; }\n")
            .diag.has_errors());
  CHECK(Lowered(
            "struct A { int x; int f() { return 1; } }\n"
            "struct W { A a; promote a{f}; }\n"
            "int g() { return 0; }\n")
            .reports(muc::DiagId::SemaPromoteTarget));
  CHECK(Lowered(
            "struct A { int f() { return 1; } }\n"
            "struct B { int f() { return 2; } }\n"
            "struct W { A a; B b; promote a; promote b; }\n"
            "int g() { return 0; }\n")
            .reports(muc::DiagId::SemaPromoteConflict));
}

MU_TEST(hir, lowers_layout_modifiers) {
  Lowered lowered(
      "packed struct P { byte a; int b; }\n"
      "align(16) struct A { int x; }\n"
      "packed align(8) union U { int i; }\n"
      "int f() { return (offsetof(P, b) as int) - 1 + (sizeof(A) as int) - 16 + "
      "(alignof(U) as int) - 8; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, rejects_invalid_alignments) {
  CHECK(Lowered("align(3) struct S { int a; }\nint f() { return 0; }\n")
            .reports(muc::DiagId::AlignPow2));
  CHECK(Lowered("align(2) struct S { int a; }\nint f() { return 0; }\n")
            .reports(muc::DiagId::AlignNatural));
  CHECK(Lowered("packed packed struct S { int a; }\nint f() { return 0; }\n")
            .reports(muc::DiagId::LayoutDuplicate));
}

MU_TEST(hir, evaluates_generic_align_expressions) {
  Lowered value_param(
      "align(N) struct S<N: isize> { int x; }\n"
      "int f() { return (sizeof(S<16>) as int) - 16 + (alignof(S<8>) as int) - 8; }\n");
  CHECK(!value_param.diag.has_errors());
  CHECK(!value_param.verify().has_value());

  Lowered sizeof_align(
      "struct Anchor { int x; int y; }\n"
      "align(sizeof(Anchor)) union U { int i; }\n"
      "int f() { return (alignof(U) as int) - 8; }\n");
  CHECK(!sizeof_align.diag.has_errors());
  CHECK(!sizeof_align.verify().has_value());

  CHECK(Lowered("align(N) struct S<N: isize> { int x; }\n"
                "int f() { S<3> s = {}; return s.x; }\n")
            .reports(muc::DiagId::AlignPow2));
}

MU_TEST(hir, lowers_anonymous_unions) {
  Lowered lowered(
      "struct S { union { int i; float f; }; int tag; }\n"
      "int f() { S s = {{1}}; s.i = 2; s.f = 1.0; return s.i + s.tag; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  Lowered method(
      "struct S { union { int x; float y; }; int get() const { return x; } }\n"
      "int f() { S s = {}; s.x = 1; return s.get() + (offsetof(S, x) as int); }\n");
  CHECK(!method.diag.has_errors());
  CHECK(!method.verify().has_value());

  CHECK(Lowered("struct S { int x; union { int x; }; }\n"
                "int f() { S s = {}; return s.x; }\n")
            .reports(muc::DiagId::SemaDuplicateName));
}

MU_TEST(hir, allows_over_aligned_union_members) {
  Lowered lowered(
      "align(16) struct A { int x; }\n"
      "union U { A a; int i; }\n"
      "int f() { return (sizeof(U) as int) - 16 + (alignof(U) as int) - 16; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  CHECK(Lowered("align(16) struct A { int x; }\n"
                "packed union U { A a; byte b; }\n"
                "int f() { return 0; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
}

MU_TEST(hir, lowers_variant_construction) {
  Lowered lowered(
      "variant V { A; B int; Pair int, int; }\n"
      "int f() { V a = V.A; V b = V.B(3); V c = V.Pair(1, 2); "
      "return (sizeof(V) as int) - 12; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("(variant #2") != std::string::npos);
}

MU_TEST(hir, rejects_bad_variant_constructions) {
  CHECK(Lowered("variant V { A; B int; }\nint f() { V x = V.B(); return 0; }\n")
            .reports(muc::DiagId::SemaArgumentCount));
  CHECK(Lowered("variant V { A; B int; }\nint f() { V x = V.C(1); return 0; }\n")
            .reports(muc::DiagId::SemaUnknownName));
  CHECK(Lowered("variant V { A; B int; }\nint f() { V x = V.A(1); return 0; }\n")
            .reports(muc::DiagId::SemaArgumentCount));
}

MU_TEST(hir, checks_static_interface_conformance) {
  Lowered lowered(
      "interface Shape { int area() const; void scale(int f); }\n"
      "class Rect : Shape { int w, h; Rect(int a, int b) { w = a; h = b; } "
      "int area() const { return w * h; } void scale(int f) { w = w * f; } }\n"
      "int main() { Rect r = new Rect(2, 3); r.scale(2); return r.area() - 24; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_dynamic_interface_dispatch) {
  Lowered lowered(
      "interface Shape { int area() const; void scale(int f); }\n"
      "class Rect : Shape { int w, h; Rect(int a, int b) { w = a; h = b; } "
      "int area() const { return w * h; } void scale(int f) { w = w * f; } }\n"
      "int apply(Shape shape) { shape.scale(2); return shape.area(); }\n"
      "int main() { Rect r = new Rect(2, 3); return apply(r) - 12; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  const std::string dump = lowered.dump();
  CHECK(dump.find("make-dynamic") != std::string::npos);
  CHECK(dump.find("dcall") != std::string::npos);
}

MU_TEST(hir, lowers_dynamic_local_and_rc) {
  Lowered lowered(
      "interface I { int get() const; }\n"
      "class Flag { int v; Flag() { v = 0; } void bump() { v = v + 1; } "
      "int get() const { return v; } }\n"
      "class C : I { Flag f; C(Flag p) { f = p; } ~C() { f.bump(); } "
      "int get() const { return f.get(); } }\n"
      "int helper(Flag f) { C c = new C(f); I d = c; return d.get(); }\n"
      "int main() { Flag f = new Flag(); int a = helper(f); return f.get() - 1 + a; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, rejects_dynamic_interface_misuse) {
  CHECK(Lowered("interface Shape { int area() const; }\n"
                "class Plain { int x; Plain() { x = 0; } }\n"
                "int apply(Shape s) { return s.area(); }\n"
                "int main() { Plain p = new Plain(); return apply(p); }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
  CHECK(Lowered("interface Shape { int area() const; }\n"
                "class R : Shape { int area() const { return 1; } }\n"
                "int apply(Shape s) { return s.scale(2); }\n"
                "int main() { R r = new R(); return apply(r); }\n")
            .reports(muc::DiagId::SemaUnknownName));
}

MU_TEST(hir, rejects_bad_interface_conformance) {
  CHECK(Lowered("interface I { int f(int x) const; }\n"
                "class C : I { int f(int x) { return x; } }\n"
                "int main() { return 0; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
  CHECK(Lowered("interface I { int f(); }\n"
                "class C : I { int g() { return 1; } }\n"
                "int main() { return 0; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
  CHECK(Lowered("class C : int { int x; }\nint main() { return 0; }\n")
            .reports(muc::DiagId::ClassBase));
}

MU_TEST(hir, lowers_for_reference_bindings) {
  Lowered lowered(
      "int main() { int[3] a = [1, 2, 3]; for ref x in a { x = x * 2; } "
      "int s = 0; for const ref y in a { s = s + y; } return s - 12; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  CHECK(Lowered("int main() { int[2] a = [1, 2]; for const ref y in a { y = 1; } "
                "return 0; }\n")
            .reports(muc::DiagId::SemaConstAssignment));
}

MU_TEST(hir, lowers_increment_and_compound_assignment) {
  Lowered lowered(
      "struct P { int x; }\n"
      "int f() { int i = 0; i++; ++i; i += 2; i -= 1; P p = {5}; p.x *= 3; ++p.x; "
      "int* q = &i; // SAFETY: i is alive here\n"
      " unsafe { *q += 1; q += 1; } return i + p.x; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, validates_interface_method_modifiers) {
  Lowered lowered(
      "interface I { int f() const; }\n"
      "interface J : I { override int f() const; }\n"
      "class C : J { C() {} int f() const { return 1; } }\n"
      "interface K : I { final override int f() const { return 2; } }\n"
      "class D : K { D() {} }\n"
      "int main() { C c = new C(); D d = new D(); return c.f() + d.f() - 3; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  CHECK(Lowered("interface I { int f() const; }\n"
                "interface J : I { int f() const; }\n"
                "int main() { return 0; }\n")
            .reports(muc::DiagId::IfaceOverrideInvalid));
  CHECK(Lowered("interface I { final int f() const; }\n"
                "int main() { return 0; }\n")
            .reports(muc::DiagId::FinalOutsideIfaceOverride));
  CHECK(Lowered("interface I { int f() const; }\n"
                "interface K : I { final override int f() const { return 2; } }\n"
                "interface L : K { override int f() const; }\n"
                "int main() { return 0; }\n")
            .reports(muc::DiagId::IfaceOverrideFinal));
}

MU_TEST(hir, downcasts_dynamic_interfaces) {
  Lowered lowered(
      "interface I { int id() const; }\n"
      "interface J : I { int size() const; }\n"
      "class A : J { int v; A(int x) { v = x; } int id() const { return v; } "
      "int size() const { return 5; } }\n"
      "class B : I { int v; B(int x) { v = x; } int id() const { return v; } }\n"
      "int main() { A a = new A(3); I i = a; int r = 0; "
      "if (i is J) { J j = i as J; r = r + j.size(); } "
      "if (i is I) { r = r + 1; } B b = new B(4); I ib = b; "
      "if (ib is J) { r = r + 100; } return r - 6; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, upcasts_dynamic_interfaces) {
  Lowered lowered(
      "interface I { int id() const; }\n"
      "interface J : I { int size() const; }\n"
      "class Box : J { int v; Box(int x) { v = x; } int id() const { return v; } "
      "int size() const { return 1; } }\n"
      "int use_i(I i) { return i.id(); }\n"
      "int main() { Box b = new Box(6); J j = b; I i = j; "
      "return use_i(i) - 6; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("(upcast ") != std::string::npos);
}

MU_TEST(hir, synthesizes_interface_default_methods) {
  Lowered lowered(
      "interface Base { int get() const; int twice() const { return get() * 2; } }\n"
      "class Box : Base { int v; Box(int x) { v = x; } int get() const { return v; } }\n"
      "int apply(Base b) { return b.twice(); }\n"
      "int main() { Box b = new Box(4); return apply(b) - 8; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, checks_cross_unit_conformance) {
  MultiLowered lowered(
      "interface Shape { int area() const; }\n",
      "class Square : Shape { int s; Square(int x) { s = x; } "
      "int area() const { return s * s; } }\n"
      "int apply(Shape x) { return x.area(); }\n"
      "int main() { Square q = new Square(3); return apply(q) - 9; }\n",
      true);
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  MultiLowered hidden(
      "private interface Secret { int value() const; }\n",
      "class C : Secret { int value() const { return 1; } }\n"
      "int main() { return 0; }\n",
      true);
  CHECK(hidden.diag.has_errors());
}

MU_TEST(hir, inherits_interface_methods_and_conformance) {
  Lowered lowered(
      "interface Named { int id() const; }\n"
      "interface NamedBox : Named { int size() const; }\n"
      "class Box : NamedBox { int v; Box(int x) { v = x; } "
      "int id() const { return v; } int size() const { return 1; } }\n"
      "int apply(Named n) { return n.id(); }\n"
      "int main() { Box b = new Box(4); return apply(b) - 4; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  CHECK(Lowered("interface Named { int id() const; }\n"
                "interface NamedBox : Named { int size() const; }\n"
                "class Box : NamedBox { int v; Box(int x) { v = x; } "
                "int id() const { return v; } }\n"
                "int main() { return 0; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
}

MU_TEST(hir, instantiates_user_generic_functions) {
  Lowered lowered(
      "T max<T>(T a, T b) { return if a > b { a } else { b }; }\n"
      "int main() { int x = max(3, 7); long y = max(10L, 4L); "
      "return x - 7 + (y as int) - 10; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  CHECK(Lowered("T pick<T>(T a) { return a; }\n"
                "int main() { return pick(); }\n")
            .reports(muc::DiagId::SemaArgumentCount));
}

MU_TEST(hir, instantiates_user_generic_structs) {
  Lowered lowered(
      "struct Box<T> { T value; }\n"
      "struct Pair<A, B> { A first; B second; }\n"
      "int main() { Box<int> b = {5}; Box<long> l = {7}; Pair<int, int> p = {1, 2}; "
      "Box<Box<int>> n = {{9}}; "
      "return b.value + (l.value as int) + p.first + p.second + n.value.value - 24; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  CHECK(Lowered("struct Box<T> { T value; }\n"
                "int f() { Box<int, long> b = {1}; return 0; }\n")
            .reports(muc::DiagId::SemaArgumentCount));
  CHECK(!Lowered("struct G<T> { T value; int get() { return 1; } }\n"
                 "int main() { G<int> g = {7}; return g.get() - 1; }\n")
             .diag.has_errors());
}

MU_TEST(hir, enforces_noexcept_functions) {
  Lowered lowered("int f() noexcept { return 3; }\nint main() { return f() - 3; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  // S14.5: `throw` is allowed inside noexcept as long as the exception does not escape;
  // an escaping one terminates at the boundary (enforced by lowering/codegen).
  Lowered thrown("const class E : Exception { private int x; E() { x = 0; } }\n"
                 "int f() noexcept { throw new E(); }\n"
                 "int main() { return 0; }\n");
  CHECK(!thrown.diag.has_errors());
  CHECK(!thrown.verify().has_value());
}

MU_TEST(hir, lowers_float_fstring_interpolation) {
  Lowered lowered(
      "int main() { double value = 1.5; String a = f\"{value}\"; "
      "String b = f\"{value:e}\"; "
      "return (a.length() as int) - 8 + (b[0] as int) - 49; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_fstring_format_specifiers) {
  Lowered lowered(
      "int main() { int value = 255; String a = f\"{value:x}\"; "
      "String b = f\"{value:X}\"; String c = f\"{value:o}\"; "
      "return (a.length() as int) - 2 + (b.length() as int) - 2 + "
      "(c.length() as int) - 3 + (a[0] as int) - 102 + "
      "(b[0] as int) - 70; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_new_expressions) {
  Lowered lowered(
      "class P { int x; int y; P(int a, int b) { this.x = a; this.y = b; } "
      "int sum() { return this.x + this.y; } }\n"
      "int main() { P p = new P(3, 4); P q = new P(b = 6, a = 1); "
      "return p.sum() + q.sum() - 14; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, accepts_named_construction_arguments) {
  Lowered lowered(
      "struct Point { int x; int y; }\n"
      "class Box { int width; int height; "
      "Box(int w, int h) { this.width = w; this.height = h; } "
      "int area() { return this.width * this.height; } }\n"
      "int main() { Point p = Point(y = 4, x = 3); Box b = new Box(h = 5, w = 2); "
      "return p.x + p.y + b.area() - 17; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_nested_aggregate_initializers) {
  Lowered lowered(
      "struct Grid { int[2] row; int[2][2] rows; }\n"
      "int main() { Grid g = {[1, 2], [[3, 4], [5, 6]]}; "
      "return g.row[0] + g.row[1] + g.rows[0][0] + g.rows[1][1] - 12; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_block_bodied_lambdas) {
  Lowered lowered(
      "int apply((int) => int f, int x) { return f(x); }\n"
      "int main() { auto twice = lambda (int x) => { int y = x * 2; return y; }; "
      "return apply(twice, 3) - 6; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_non_capturing_lambdas) {
  Lowered lowered(
      "int apply((int) => int f, int x) { return f(x); }\n"
      "int main() { auto inc = lambda (int x) => x + 1; "
      "return apply(inc, 1) - 2 + apply(lambda (int y) => y * 2, 4) - 8; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_para_expressions) {
  Lowered lowered(
      "int square(int x) { return x * x; }\n"
      "int main() { int[3] r = para { {square(1)} {square(2)} {square(3)} }; "
      "return r[0] + r[1] + r[2] - 14; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, calls_function_pointer_fields) {
  Lowered lowered(
      "int triple(int x) { return x * 3; }\n"
      "struct Ops { (int) => int apply; }\n"
      "class Box { (int) => int apply; "
      "Box((int) => int f) { this.apply = f; } }\n"
      "int main() { Ops ops = {triple}; Box box = new Box(triple); "
      "return ops.apply(2) - 6 + box.apply(3) - 9; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, allows_compound_assignment_through_indexes) {
  Lowered lowered(
      "int main() { int[3] a = [1, 2, 3]; a[1] += 4; a[0] *= 2; "
      "return a[0] + a[1] + a[2] - 11; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, allows_field_and_method_access_on_prvalues) {
  Lowered lowered(
      "class Counter { int value; Counter(int v) { this.value = v; } "
      "Counter next() { return new Counter(this.value + 1); } "
      "int get() { return this.value; } }\n"
      "Counter base() { return new Counter(4); }\n"
      "int main() { return base().next().get() - 5; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, rejects_indirect_ref_capture_returns) {
  CHECK(Lowered(
            "delegate (int) => int make() { int value = 1; "
            "auto f = lambda [ref value](int x) => x + value; return f; }\n"
            "int main() { auto f = make(); return f(1); }\n")
            .reports(muc::DiagId::BorrowEscape));
}

MU_TEST(hir, rejects_ref_captures_escaping_by_return) {
  CHECK(Lowered(
            "delegate (int) => int make() { int value = 1; "
            "return lambda [ref value](int x) => x + value; }\n"
            "int main() { auto f = make(); return f(1); }\n")
            .reports(muc::DiagId::BorrowEscape));
}

MU_TEST(hir, rejects_ref_capture_of_value_parameter) {
  CHECK(Lowered(
            "delegate (int) => int make(int x) { return lambda [ref x](int y) => x + y; }\n"
            "int main() { auto f = make(3); return f(1) - 4; }\n")
            .reports(muc::DiagId::BorrowEscape));
}

MU_TEST(hir, rejects_indirect_parameter_ref_escape) {
  CHECK(Lowered(
            "delegate (int) => int make(int x) { auto f = lambda [ref x](int y) => x + y; "
            "return f; }\n"
            "int main() { auto f = make(3); return f(1) - 4; }\n")
            .reports(muc::DiagId::BorrowEscape));
}

MU_TEST(hir, rejects_nested_capture_ref_escape) {
  CHECK(Lowered(
            "delegate (int) => int make() { int value = 1; "
            "auto a = lambda [ref value](int y) => value + y; "
            "return lambda [a](int y) => a(y); }\n"
            "int main() { auto f = make(); return f(1) - 2; }\n")
            .reports(muc::DiagId::BorrowEscape));
}

MU_TEST(hir, rejects_tainted_capture_returned_from_lambda_body) {
  CHECK(Lowered(
            "delegate (int) => int make() { int value = 1; "
            "auto a = lambda [ref value](int y) => value + y; "
            "auto b = lambda [a](int y) => a; return a(1); }\n"
            "int main() { return make() - 2; }\n")
            .reports(muc::DiagId::BorrowEscape));
}

MU_TEST(hir, allows_tainted_captures_that_stay_in_scope) {
  Lowered lowered(
      "int compute(int start) { "
      "auto step = lambda [ref start](int by) => { start = start + by; return start; }; "
      "return step(2); }\n"
      "int main() { return compute(1) - 3; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, keeps_ref_escape_state_per_function) {
  Lowered lowered(
      "int a() { int value = 1; auto f = lambda [ref value](int y) => value + y; "
      "return f(2); }\n"
      "delegate (int) => int b() { int z = 2; auto g = lambda [z](int y) => z + y; "
      "return g; }\n"
      "int main() { auto f = b(); return a() + f(1) - 6; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, rejects_struct_literal_ref_escape) {
  CHECK(Lowered(
            "struct W { delegate (int) => int f; }\n"
            "W make() { int value = 1; W w = { lambda [ref value](int y) => value + y }; "
            "return w; }\n"
            "int main() { W w = make(); return w.f(1) - 2; }\n")
            .reports(muc::DiagId::BorrowEscape));
}

MU_TEST(hir, rejects_variant_payload_ref_escape) {
  CHECK(Lowered(
            "delegate (int) => int make() { int value = 1; "
            "Option<delegate (int) => int> o = Some(lambda [ref value](int y) => value + y); "
            "match o { Some(f): { return f; } None: { return lambda [value](int y) => y; } } }\n"
            "int main() { auto f = make(); return f(1) - 2; }\n")
            .reports(muc::DiagId::BorrowEscape));
}

MU_TEST(hir, allows_wrapped_ref_captures_in_scope) {
  Lowered lowered(
      "struct W { delegate (int) => int f; }\n"
      "int make() { int value = 1; W w = { lambda [ref value](int y) => value + y }; "
      "return w.f(2); }\n"
      "int main() { return make() - 3; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, rejects_ref_escape_through_a_handle_parameter) {
  CHECK(Lowered(
            "int inc(int y) { return y + 1; }\n"
            "class Box { delegate (int) => int f; "
            "Box(delegate (int) => int x) { this.f = x; } }\n"
            "void register(Box b, delegate (int) => int x) { b.f = x; }\n"
            "delegate (int) => int make() { int value = 1; Box b = new Box(inc); "
            "register(b, lambda [ref value](int y) => value + y); return b.f; }\n"
            "int main() { auto f = make(); return f(1) - 2; }\n")
            .reports(muc::DiagId::BorrowEscape));
}

MU_TEST(hir, rejects_ref_escape_through_a_returned_parameter) {
  CHECK(Lowered(
            "delegate (int) => int identity(delegate (int) => int f) { return f; }\n"
            "delegate (int) => int make() { int value = 1; "
            "auto g = lambda [ref value](int y) => value + y; return identity(g); }\n"
            "int main() { auto f = make(); return f(1) - 2; }\n")
            .reports(muc::DiagId::BorrowEscape));
}

MU_TEST(hir, allows_forwarding_refs_through_calling_functions) {
  Lowered lowered(
      "int apply(delegate (int) => int f, int x) { return f(x); }\n"
      "int run(delegate (int) => int f) { return apply(f, 2); }\n"
      "int make() { int value = 1; "
      "auto g = lambda [ref value](int y) => value + y; return run(g); }\n"
      "int main() { return make() - 3; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, allows_constructing_with_a_ref_capture_in_scope) {
  Lowered lowered(
      "class W { delegate (int) => int f; W(delegate (int) => int x) { this.f = x; } }\n"
      "int make() { int value = 1; W w = new W(lambda [ref value](int y) => value + y); "
      "return w.f(2); }\n"
      "int main() { return make() - 3; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, rejects_returning_a_constructed_ref_capture) {
  CHECK(Lowered(
            "class W { delegate (int) => int f; W(delegate (int) => int x) { this.f = x; } }\n"
            "W make() { int value = 1; W w = new W(lambda [ref value](int y) => value + y); "
            "return w; }\n"
            "int main() { W w = make(); return w.f(1) - 2; }\n")
            .reports(muc::DiagId::BorrowEscape));
}

MU_TEST(hir, rejects_ref_escape_through_a_wrapping_call) {
  CHECK(Lowered(
            "struct Cursor { delegate (int) => int a; delegate (int) => int b; }\n"
            "Cursor cursor(delegate (int) => int a, delegate (int) => int b) {\n"
            "  return Cursor(a, b); }\n"
            "delegate (int) => int make() { int i = 1; "
            "Cursor c = cursor(lambda [ref i](int y) => i + y, lambda [ref i](int y) => i - y); "
            "return c.a; }\n"
            "int main() { auto f = make(); return f(1) - 2; }\n")
            .reports(muc::DiagId::BorrowEscape));
}

MU_TEST(hir, captures_lambda_delegates) {
  Lowered lowered(
      "int inc(int x) { return x + 1; }\n"
      "int apply(delegate (int) => int f, int x) { return f(x); }\n"
      "int main() { delegate (int) => int d = inc; "
      "auto g = lambda [d](int x) => d(x) + 1; "
      "return apply(g, 2) - 4; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, captures_lambda_this) {
  Lowered lowered(
      "class C { int v; C(int x) { this.v = x; } "
      "int apply() { auto f = lambda [this](int y) => this.v + y; return f(3); } }\n"
      "int main() { C c = new C(5); return c.apply() - 8; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, captures_lambda_references) {
  Lowered lowered(
      "int apply(delegate (int) => int f, int x) { return f(x); }\n"
      "int main() { int value = 1; auto f = lambda [ref value](int x) => x + value; "
      "value = 5; return apply(f, 3) - 8; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, captures_lambda_class_handles) {
  Lowered lowered(
      "class C { int v; C(int x) { this.v = x; } int get() { return this.v; } }\n"
      "int apply(delegate (int) => int f, int x) { return f(x); }\n"
      "int main() { C c = new C(7); "
      "auto f = lambda [c](int x) => c.get() + x; "
      "return apply(f, 1) - 8; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, captures_lambda_values) {
  Lowered lowered(
      "int apply(delegate (int) => int f, int x) { return f(x); }\n"
      "int main() { int base = 10; auto add = lambda [base](int x) => x + base; "
      "return apply(add, 5) - 15; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, iterates_dynamic_arrays) {
  Lowered lowered(
      "int main() { int[] a = new int[3]; a[0] = 1; a[1] = 2; a[2] = 3; "
      "int sum = 0; for x in a { sum = sum + x; } return sum - 6; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, allocates_dynamic_arrays) {
  Lowered lowered(
      "int main() { int[] values = new int[4]; "
      "return values.length() as int - 4; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, selects_constructor_overloads_by_argument_type) {
  Lowered lowered(
      "class Pick { int value; Pick(int x) { this.value = x; } "
      "Pick(bool b) { this.value = 10; } int get() { return this.value; } }\n"
      "int main() { Pick a = new Pick(7); Pick b = new Pick(true); "
      "return a.get() - 7 + b.get() - 10; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, drops_top_level_locals_when_leaving_by_exception) {
  Lowered lowered(
      "nocopy nomove struct Guard { int* flag; ~Guard() { "
      "// SAFETY: flag points at a live caller local\n"
      "unsafe { *flag = *flag + 1; } } }\n"
      "const class E : Exception { E(int x) { } }\n"
      "int fail(int* flag) { Guard g = {flag}; throw new E(0); }\n"
      "int main() { int flag = 0; "
      "try { int x = fail(&flag); } catch (E e) { } "
      "return flag - 1; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, drops_block_locals_on_call_exceptions) {
  Lowered lowered(
      "nocopy nomove struct Guard { int* flag; ~Guard() { "
      "// SAFETY: flag points at a live caller local\n"
      "unsafe { *flag = *flag + 1; } } }\n"
      "int boom() { int[2] a = [1, 2]; return a[5]; }\n"
      "int main() { int flag = 0; "
      "try { { Guard g = {&flag}; int x = boom(); } } "
      "catch (IndexException e) { } return flag - 1; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, drops_block_locals_on_throw) {
  Lowered lowered(
      "nocopy nomove struct Guard { int* flag; ~Guard() { "
      "// SAFETY: flag points at a live caller local\n"
      "unsafe { *flag = *flag + 1; } } }\n"
      "const class E : Exception { E(int x) { } }\n"
      "int main() { int flag = 0; "
      "try { { Guard g = {&flag}; throw new E(0); } } catch (E e) { } "
      "return flag - 1; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, fills_fstring_fields) {
  Lowered lowered(
      "int main() { int value = 42; String a = f\"{value:*<7}\"; "
      "String b = f\"{value:*>7}\"; String c = f\"{value:*^7}\"; "
      "return (a.length() as int) - 7 + (b.length() as int) - 7 + "
      "(c.length() as int) - 7 + (a[6] as int) - 42 + "
      "(b[0] as int) - 42 + (c[3] as int) - 50; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, centers_fstring_fields) {
  Lowered lowered(
      "int main() { int value = 42; String a = f\"{value:^7}\"; "
      "return (a.length() as int) - 7 + (a[0] as int) - 32 + "
      "(a[2] as int) - 52 + (a[6] as int) - 32; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, aligns_fstring_fields) {
  Lowered lowered(
      "int main() { int value = 42; String a = f\"{value:<5}\"; "
      "String b = f\"{value:>5}\"; "
      "return (a.length() as int) - 5 + (b.length() as int) - 5 + "
      "(a[4] as int) - 32 + (b[0] as int) - 32; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, formats_float_precision) {
  Lowered lowered(
      "int main() { double value = 1.5; String a = f\"{value:.2f}\"; "
      "String b = f\"{value:6.2f}\"; "
      "return (a.length() as int) - 4 + (b.length() as int) - 6 + "
      "(a[3] as int) - 48; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, pads_integer_fstring_widths) {
  Lowered lowered(
      "int main() { int value = 42; String a = f\"{value:04}\"; "
      "String b = f\"{value:4}\"; "
      "return (a.length() as int) - 4 + (b.length() as int) - 4 + "
      "(a[0] as int) - 48; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, drops_block_locals_on_early_return) {
  Lowered lowered(
      "nocopy nomove struct Guard { int* flag; ~Guard() { "
      "// SAFETY: flag points at a live caller local\n"
      "unsafe { *flag = *flag + 1; } } }\n"
      "int main() { int flag = 0; { Guard g = {&flag}; return flag; } }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, drops_struct_locals_at_block_exit) {
  Lowered lowered(
      "nocopy nomove struct Guard { int* flag; ~Guard() { "
      "// SAFETY: flag points at a live caller local\n"
      "unsafe { *flag = *flag + 1; } } }\n"
      "int main() { int flag = 0; { Guard g = {&flag}; } flag = 7; "
      "return flag - 7; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, calls_delegate_fields) {
  Lowered lowered(
      "int triple(int x) { return x * 3; }\n"
      "struct Ops { delegate (int) => int apply; }\n"
      "int main() { Ops ops = {triple}; return ops.apply(4) - 12; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, compares_two_delegates) {
  Lowered lowered(
      "int triple(int x) { return x * 3; }\n"
      "int main() { delegate (int) => int a = triple; "
      "delegate (int) => int b = triple; delegate (int) => int n = null; "
      "int same = if a == b { 1 } else { 0 }; "
      "int different = if a != n { 1 } else { 0 }; return same + different - 2; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, compares_delegates_with_null) {
  Lowered lowered(
      "int triple(int x) { return x * 3; }\n"
      "int main() { delegate (int) => int d = triple; "
      "delegate (int) => int n = null; "
      "int ok = if d != null { 1 } else { 0 }; "
      "int empty = if n == null { 1 } else { 0 }; return ok + empty - 2; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, checks_null_delegate_calls) {
  Lowered lowered(
      "int apply(delegate (int) => int f, int x) { return f(x); }\n"
      "int main() { delegate (int) => int d = null; "
      "try { int x = apply(d, 1); return 1; } "
      "catch (NullReferenceException e) { return 0; } }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_non_capturing_delegates) {
  Lowered lowered(
      "int triple(int x) { return x * 3; }\n"
      "int apply(delegate (int) => int f, int x) { return f(x); }\n"
      "int main() { delegate (int) => int d = triple; "
      "return apply(triple, 4) - 12 + d(2) - 6; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, folds_constant_global_initializers) {
  Lowered lowered(
      "export int base = 3; export int computed = 2 * (3 + 4) - 1; "
      "export bool flag = 2 < 3; export double ratio = 1.0 / 4.0;\n"
      "int main() { // SAFETY: single-threaded access\n"
      " unsafe { int ok = if flag { 1 } else { 0 }; "
      "int ratio_ok = if ratio > 0.2 { 1 } else { 0 }; "
      "return computed - 13 + ok + ratio_ok - 2; } }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, keeps_self_members_static_only) {
  Lowered lowered(
      "interface Cloneable { Self clone(); int id(); }\n"
      "class Item : Cloneable { int value; Item(int v) { this.value = v; } "
      "Item clone() { return new Item(this.value); } "
      "int id() { return this.value; } }\n"
      "int read(Cloneable item) { return item.id(); }\n"
      "int main() { Item item = new Item(6); Cloneable view = item; "
      "return read(view) - 6; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  CHECK(Lowered(
            "interface Cloneable { Self clone(); int id(); }\n"
            "class Item : Cloneable { int value; Item(int v) { this.value = v; } "
            "Item clone() { return new Item(this.value); } "
            "int id() { return this.value; } }\n"
            "int main() { Item item = new Item(6); Cloneable view = item; "
            "Cloneable copy = view.clone(); return copy.id(); }\n")
            .reports(muc::DiagId::SemaUnsupported));
}

MU_TEST(hir, selects_constructor_overloads_by_arity) {
  Lowered lowered(
      "class Pair { int x; int y; "
      "Pair(int a) { this.x = a; this.y = 0; } "
      "Pair(int a, int b) { this.x = a; this.y = b; } "
      "int sum() { return this.x + this.y; } }\n"
      "int main() { Pair one = new Pair(3); Pair two = new Pair(1, 2); "
      "return one.sum() - 3 + two.sum() - 3; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  Lowered literal_ranked(
      "class Pair { int x; Pair(int a, int b) { this.x = a + b; } "
      "Pair(long a, long b) { this.x = a as int; } }\n"
      "int main() { Pair p = new Pair(1, 2); return p.x; }\n");
  CHECK(!literal_ranked.diag.has_errors());
  CHECK(!literal_ranked.verify().has_value());
}

MU_TEST(hir, checks_compile_time_predicate_constraints) {
  Lowered lowered(
      "interface Action { int run(); }\n"
      "class Job : Action { int value; Job(int v) { this.value = v; } "
      "int run() { return this.value; } }\n"
      "int run_job<T>(T job) where T: is_class(T) & Action { return job.run(); }\n"
      "int double_it<T>(T x) where T: is_value(T) { return x * 2; }\n"
      "int main() { Job job = new Job(5); "
      "return run_job(job) - 5 + double_it(4) - 8; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  CHECK(Lowered(
            "class Job { int value; Job(int v) { this.value = v; } }\n"
            "int double_it<T>(T x) where T: is_value(T) { return x * 2; }\n"
            "int main() { Job job = new Job(1); return double_it(job); }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
}

MU_TEST(hir, checks_compound_generic_constraints) {
  Lowered lowered(
      "interface Add { int add(int x); }\n"
      "interface Mul { int mul(int x); }\n"
      "class Calc : Add, Mul { int base; Calc(int b) { this.base = b; } "
      "int add(int x) { return this.base + x; } "
      "int mul(int x) { return this.base * x; } }\n"
      "int combine<T>(T value, int x) where T: Add & Mul { "
      "return value.add(x) + value.mul(x); }\n"
      "int twice<T>(T x) where T: int | long { return x * 2; }\n"
      "int main() { Calc calc = new Calc(3); "
      "return combine(calc, 2) - 11 + twice(4) - 8; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  CHECK(Lowered(
            "interface Add { int add(int x); }\n"
            "interface Mul { int mul(int x); }\n"
            "class OnlyAdd : Add { int add(int x) { return x; } }\n"
            "int combine<T>(T value, int x) where T: Add & Mul { return value.add(x); }\n"
            "int main() { OnlyAdd a = new OnlyAdd(); return combine(a, 1); }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
}

MU_TEST(hir, stores_interface_values_in_arrays) {
  Lowered lowered(
      "interface Getter { int get(); }\n"
      "class IntBox : Getter { int value; IntBox(int v) { this.value = v; } "
      "int get() { return this.value; } }\n"
      "int main() { IntBox a = new IntBox(3); IntBox b = new IntBox(4); "
      "Getter[2] gs = [a, b]; "
      "return gs[0].get() + gs[1].get() - 7; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, inherits_generic_interfaces) {
  Lowered lowered(
      "interface Base<T> { T get(); }\n"
      "interface Named<T> : Base<T> { String name(); }\n"
      "class Item : Named<int> { int value; Item(int v) { this.value = v; } "
      "int get() { return this.value; } String name() { return \"item\"; } }\n"
      "int read(Named<int> n) { return n.get() + (n.name().length() as int); }\n"
      "int main() { Item item = new Item(7); Named<int> n = item; "
      "return read(n) - 11; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, dispatches_through_static_interface_values) {
  Lowered lowered(
      "interface Getter { int get(); }\n"
      "class IntBox : Getter { int value; IntBox(int v) { this.value = v; } "
      "int get() { return this.value; } }\n"
      "int read(Getter g) { return g.get(); }\n"
      "int main() { IntBox box = new IntBox(9); Getter g = box; "
      "return read(g) - 9; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_generic_interfaces) {
  Lowered lowered(
      "interface Getter<T> { T get(); }\n"
      "class IntBox : Getter<int> { int value; "
      "IntBox(int v) { this.value = v; } int get() { return this.value; } }\n"
      "int read(Getter<int> g) { return g.get(); }\n"
      "int main() { IntBox b = new IntBox(9); Getter<int> g = b; "
      "return read(g) - 9; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_generic_struct_methods) {
  Lowered lowered(
      "struct Box<T> { T value; T get() const { return this.value; } }\n"
      "int main() { Box<int> b = {7}; return b.get() - 7; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, checks_unsafe_and_noexcept_function_types) {
  CHECK(Lowered("unsafe int inc(int x) { return x + 1; }\n")
            .reports(muc::DiagId::UnsafeFnSafetyDocMissing));
  Lowered lowered(
      "/// # Safety: no preconditions beyond an integer.\n"
      "unsafe int inc(int x) { return x + 1; }\n"
      "int apply_unsafe(unsafe (int) => int f, int x) { "
      "// SAFETY: caller supplies a valid unsafe function value\n"
      "unsafe { return f(x); } }\n"
      "int main() { return apply_unsafe(inc, 1) - 2; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  CHECK(Lowered("/// # Safety: no preconditions beyond an integer.\n"
                "unsafe int inc(int x) { return x + 1; }\n"
                "int apply_plain((int) => int f, int x) { return f(x); }\n"
                "int main() { return apply_plain(inc, 1); }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
  CHECK(Lowered("int safe(int x) noexcept { return x; }\n"
                "int apply_plain((int) => int f, int x) { return f(x); }\n"
                "int main() { return apply_plain(safe, 1); }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
  CHECK(Lowered("/// # Safety: no preconditions beyond an integer.\n"
                "unsafe int inc(int x) { return x + 1; }\n"
                "int apply_unsafe(unsafe (int) => int f, int x) { return f(x); }\n"
                "int main() { return 0; }\n")
            .reports(muc::DiagId::SemaUnsafeRequired));
}

MU_TEST(hir, lowers_function_pointer_values_and_calls) {
  Lowered lowered(
      "int add(int a, int b) { return a + b; }\n"
      "int apply((int, int) => int f, int x, int y) { return f(x, y); }\n"
      "int main() { return apply(add, 4, 5) - 9; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("(fn add)") != std::string::npos);
}

MU_TEST(hir, lowers_variadic_extern_calls) {
  Lowered lowered(
      "extern int _snprintf(byte* buffer, isize count, byte* format, ...);\n"
      "int main() { byte[8] buf = [0, 0, 0, 0, 0, 0, 0, 0]; "
      "byte[3] fmt = [37, 100, 0]; // SAFETY: buffer is large enough\n"
      "unsafe { int n = _snprintf(&buf[0], 8, &fmt[0], 42); "
      "if (n != 2) { return 1; } } "
      "return (buf[0] as int) + (buf[1] as int) - 102; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, enforces_generic_constraints) {
  Lowered lowered(
      "interface Ident { int id() const; }\n"
      "class Good : Ident { int v; Good(int x) { v = x; } "
      "int id() const { return v; } }\n"
      "T pass<T>(T x) where T: Ident { return x; }\n"
      "class Wrap<T> where T: Ident { T v; Wrap(T x) { v = x; } T get() const { return v; } }\n"
      "int main() { Good g = new Good(1); Good h = pass(g); Wrap<Good> w = Wrap<Good>(g); "
      "Good t = w.get(); return h.id() + t.id() - 2; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  CHECK(Lowered("interface Ident { int id() const; }\n"
                "class Bad { int v; Bad(int x) { v = x; } int id() const { return v; } }\n"
                "T pass<T>(T x) where T: Ident { return x; }\n"
                "int main() { Bad b = new Bad(1); pass(b); return 0; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
  CHECK(Lowered("interface Ident { int id() const; }\n"
                "class Bad { int v; Bad(int x) { v = x; } }\n"
                "class Wrap<T> where T: Ident { T v; Wrap(T x) { v = x; } }\n"
                "int main() { Bad b = new Bad(1); Wrap<Bad> w = Wrap<Bad>(b); return 0; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
}

MU_TEST(hir, drops_struct_locals_with_destructors) {
  Lowered lowered(
      "nocopy nomove struct Guard { int* flag; ~Guard() { "
      "// SAFETY: flag points at a live caller local\n"
      "unsafe { *flag = *flag + 1; } } }\n"
      "int helper(int* f) { Guard g = {f}; return 0; }\n"
      "int main() { int flag = 0; helper(&flag); return flag - 1; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, calls_copy_and_move_lifecycle_hooks) {
  Lowered lowered(
      "struct S { int* counter; S(int* p) { counter = p; } ~S() {} "
      "S(const ref S other) { counter = other.counter; } "
      "void operator=(const ref S other) { counter = other.counter; } "
      "S(move S other) { counter = other.counter; } "
      "void operator=(move S other) { counter = other.counter; } }\n"
      "int main() { int n = 0; S a = S(&n); "
      "S b = a; b = a; S c = move b; c = move a; return 0; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  CHECK_EQ(lowered.unit.copy_constructors.size(), 1u);
  CHECK_EQ(lowered.unit.move_constructors.size(), 1u);
  CHECK_EQ(lowered.unit.copy_assignments.size(), 1u);
  CHECK_EQ(lowered.unit.move_assignments.size(), 1u);
  const std::string dump = std::string(lowered.dump());
  CHECK(dump.find("(call S.__copy_ctor ") != std::string::npos);
  CHECK(dump.find("(call S.__copy_assign ") != std::string::npos);
  CHECK(dump.find("(call S.__move_ctor ") != std::string::npos);
  CHECK(dump.find("(call S.__move_assign ") != std::string::npos);
}

MU_TEST(hir, calls_copy_hook_for_by_value_arguments_and_returns) {
  Lowered lowered(
      "struct S { int* counter; S(int* p) { counter = p; } ~S() {} "
      "S(const ref S other) { counter = other.counter; } "
      "void operator=(const ref S other) { counter = other.counter; } "
      "S(move S other) { counter = other.counter; } "
      "void operator=(move S other) { counter = other.counter; } }\n"
      "S identity(S value) { return value; }\n"
      "int consume(S value) { return 0; }\n"
      "int main() { int n = 0; S a = S(&n); S b = identity(a); consume(a); return 0; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  const std::string dump = std::string(lowered.dump());
  const std::string needle = "(call S.__copy_ctor ";
  std::size_t calls = 0;
  for (std::size_t at = dump.find(needle); at != std::string::npos;
       at = dump.find(needle, at + needle.size())) {
    ++calls;
  }
  CHECK_EQ(calls, 3u);  // argument to identity, its returned value, argument to consume
}

MU_TEST(hir, aggregate_literal_does_not_call_copy_hook) {
  Lowered lowered(
      "struct S { int* counter; S(int* p) { counter = p; } ~S() {} "
      "S(const ref S other) { counter = other.counter; } "
      "void operator=(const ref S other) { counter = other.counter; } "
      "S(move S other) { counter = other.counter; } "
      "void operator=(move S other) { counter = other.counter; } }\n"
      "int main() { int n = 0; S a = S(&n); return 0; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("(call S.__copy_ctor ") == std::string_view::npos);
}

MU_TEST(hir, tracks_moved_from_values) {
  Lowered good(
      "struct S { int v; }\n"
      "int main() { S a = S(1); S b = move a; a = S(2); "
      "return a.v + b.v - 3; }\n");
  CHECK(!good.diag.has_errors());
  CHECK(!good.verify().has_value());
  Lowered read_after_move(
      "struct S { int v; }\n"
      "int main() { S a = S(1); S b = move a; return a.v; }\n");
  CHECK(read_after_move.diag.has_errors());
  Lowered move_twice(
      "struct S { int v; }\n"
      "int main() { S a = S(1); S b = move a; S c = move a; return 0; }\n");
  CHECK(move_twice.diag.has_errors());
  Lowered branch_move(
      "struct S { int v; }\n"
      "int main() { S a = S(1); if a.v > 0 { S b = move a; } return a.v; }\n");
  // Strict (Rust-like): a value moved on any path is possibly moved afterwards.
  CHECK(branch_move.diag.has_errors());
  Lowered all_paths_move(
      "struct S { int v; }\n"
      "int main() { S a = S(1); int c = 1; S b = S(0); "
      "if c > 0 { b = move a; } else { b = move a; } return a.v; }\n");
  CHECK(all_paths_move.diag.has_errors());
  Lowered loop_move(
      "struct S { int v; }\n"
      "int main() { S a = S(1); for (int i = 0; i < 1; i++) { S b = move a; } "
      "return a.v; }\n");
  CHECK(loop_move.diag.has_errors());
  Lowered partial_read(
      "struct I { int v; } struct O { I a; I b; }\n"
      "int main() { O o = O(I(1), I(2)); I x = move o.a; return o.a.v; }\n");
  CHECK(partial_read.diag.has_errors());
  Lowered partial_other(
      "struct I { int v; } struct O { I a; I b; }\n"
      "int main() { O o = O(I(1), I(2)); I x = move o.a; "
      "o.a = I(3); return o.b.v + o.a.v + x.v; }\n");
  CHECK(!partial_other.diag.has_errors());
  Lowered match_all_move(
      "struct S { int v; }\n"
      "int main() { S a = S(1); int c = 0; S b = S(0); "
      "match c { 0: { b = move a; } _: { b = move a; } } return a.v; }\n");
  CHECK(match_all_move.diag.has_errors());
  Lowered match_one_move(
      "struct S { int v; }\n"
      "int main() { S a = S(1); int c = 0; S b = S(0); "
      "match c { 0: { b = move a; } _: { b = S(2); } } return a.v; }\n");
  // Strict: one arm moves, so the value is possibly moved after the match.
  CHECK(match_one_move.diag.has_errors());

  Lowered branch_reinit(
      "struct S { int v; }\n"
      "int main() { S a = S(1); int c = 1; "
      "if c > 0 { S b = move a; a = S(2); } else { a = S(3); } return a.v; }\n");
  CHECK(!branch_reinit.diag.has_errors());

  Lowered dynamic_index_safe(
      "struct S { int v; }\n"
      "int main() { S[3] a = [S(1), S(2), S(3)]; int i = 0; S x = move a[i]; return x.v; }\n");
  CHECK(dynamic_index_safe.diag.has_errors());

  Lowered dynamic_index_unsafe(
      "struct S { int v; }\n"
      "int main() { S[3] a = [S(1), S(2), S(3)]; int i = 0; int j = 1; "
      "// SAFETY: test assumes i and j address different elements\n"
      "unsafe { S x = move a[i]; if x.v != 1 { return 1; } return a[j].v; } }\n");
  CHECK(!dynamic_index_unsafe.diag.has_errors());

  Lowered ref_move_out(
      "struct S { int v; }\n"
      "void f(ref S b) { S x = move b; x.v = x.v; }\n"
      "int main() { S a = S(1); f(a); return a.v; }\n");
  CHECK(ref_move_out.diag.has_errors());

  Lowered ref_move_reinit(
      "struct S { int v; }\n"
      "void f(ref S b) { S x = move b; b = S(x.v + 1); }\n"
      "int main() { S a = S(1); f(a); return a.v; }\n");
  CHECK(!ref_move_reinit.diag.has_errors());

  Lowered move_param_call_moved(
      "struct S { int v; }\n"
      "void f(move S b) { S x = move b; x.v = x.v; }\n"
      "int main() { S a = S(1); f(move a); return a.v; }\n");
  CHECK(move_param_call_moved.diag.has_errors());

  Lowered move_param_call_reinit(
      "struct S { int v; }\n"
      "void f(move S b) { S x = move b; x.v = x.v; }\n"
      "int main() { S a = S(1); f(move a); a = S(2); return a.v; }\n");
  CHECK(!move_param_call_reinit.diag.has_errors());

  Lowered conditional_arms(
      "struct S { int v; }\n"
      "int v_of(S s) { return s.v; }\n"
      "int pick(S a, int c) { return if c > 0 { v_of(move a) } else { a.v }; }\n"
      "int main() { S s = S(1); return pick(s, 1) - 1; }\n");
  CHECK(!conditional_arms.diag.has_errors());

  Lowered throw_while_moved(
      "struct S { int v; }\n"
      "int may_throw() { return 0; }\n"
      "void f(ref S b) { S x = move b; int y = may_throw(); b = S(x.v + y); }\n"
      "int main() { S s = S(1); f(s); return s.v; }\n");
  CHECK(throw_while_moved.diag.has_errors());

  Lowered reinit_before_throw(
      "struct S { int v; }\n"
      "int may_throw() { return 0; }\n"
      "void f(ref S b) { S x = move b; b = S(x.v); int y = may_throw(); "
      "b = S(x.v + y); }\n"
      "int main() { S s = S(1); f(s); return s.v; }\n");
  CHECK(!reinit_before_throw.diag.has_errors());

  Lowered noexcept_while_moved(
      "struct S { int v; }\n"
      "void quiet() noexcept {}\n"
      "void f(ref S b) { S x = move b; quiet(); b = S(x.v); }\n"
      "int main() { S s = S(1); f(s); return s.v; }\n");
  CHECK(!noexcept_while_moved.diag.has_errors());
}

MU_TEST(hir, lowers_field_writes_through_ref_returns) {
  Lowered lowered(
      "struct I { int v; } struct O { I inner; ref I get() { return inner; } }\n"
      "int main() { O o = O(I(1)); if o.get().v != 1 { return 1; } "
      "o.get().v = 5; o.get().v += 2; return o.get().v - 7; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_compound_assignment_through_ref_returns) {
  Lowered lowered(
      "struct B { int a; ref int operator[](isize i) { return a; } "
      "ref int get() { return a; } }\n"
      "int main() { B b = B(1); b[0] += 2; b.get() += 3; b.get() = 10; "
      "return b.a - 10; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  Lowered const_compound(
      "struct B { int a; const ref int get() const { return a; } }\n"
      "int main() { B b = B(1); b.get() += 2; return 0; }\n");
  CHECK(const_compound.diag.has_errors());
}

MU_TEST(hir, lowers_ref_lvalue_writes) {
  Lowered lowered(
      "ref int first(ref int x) { return x; }\n"
      "struct Buf { int a; ref int operator[](isize i) { return a; } }\n"
      "int main() { int x = 1; first(x) = 4; Buf b = Buf(1); b[0] = 7; "
      "return b.a - 7; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, rejects_const_ref_lvalue_writes) {
  Lowered returned(
      "const ref int peek(ref int x) { return x; }\n"
      "int main() { int a = 1; peek(a) = 2; return 0; }\n");
  CHECK(returned.diag.has_errors());
  Lowered indexed(
      "struct Buf { int a; const ref int operator[](isize i) const { return a; } }\n"
      "int main() { Buf b = Buf(1); b[0] = 2; return 0; }\n");
  CHECK(indexed.diag.has_errors());
}

MU_TEST(hir, hooks_and_operators_use_ref_parameters) {
  Lowered lowered(
      "struct S { int v; S(int x) { v = x; } ~S() { } "
      "S(const ref S other) { v = other.v; } "
      "void operator=(const ref S other) { v = other.v; } "
      "S(move S other) { v = other.v; } "
      "void operator=(move S other) { v = other.v; } "
      "static S operator+(const ref S left, const ref S right) { return S(left.v + right.v); } }\n"
      "int main() { S a = S(1); S b = a; b = a; S c = a + b; return c.v - 2; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("other: S*") != std::string_view::npos);
  Lowered generic_ref(
      "void set<T>(ref T x, T v) { x = v; }\n"
      "int main() { int a = 1; set(a, 5); return a - 5; }\n");
  CHECK(!generic_ref.diag.has_errors());
  CHECK(!generic_ref.verify().has_value());
  Lowered interface_ref(
      "interface I { void f(ref int x); }\n"
      "class C : I { C() { } void f(ref int x) { x = x + 1; } }\n"
      "int main() { C c = new C(); I i = c; int a = 1; i.f(a); "
      "return a - 2; }\n");
  CHECK(!interface_ref.diag.has_errors());
  CHECK(!interface_ref.verify().has_value());
  Lowered interface_mismatch(
      "interface I { void f(ref int x); }\n"
      "class C : I { C() { } void f(int x) { x = x + 1; } }\n"
      "int main() { return 0; }\n");
  CHECK(interface_mismatch.diag.has_errors());
}

MU_TEST(hir, iterates_cursor_containers) {
  Lowered direct(
      "struct C { int i; C(int x) { i = x; } "
      "Option<int> next() { if i >= 3 { return None; } i = i + 1; return Some(i); } }\n"
      "int main() { C c = C(0); int s = 0; for x in c { s = s + x; } "
      "return s - 6; }\n");
  CHECK(!direct.diag.has_errors());
  CHECK(!direct.verify().has_value());
  Lowered with_iterator(
      "struct C { int i; C(int x) { i = x; } "
      "Option<int> next() { if i >= 3 { return None; } i = i + 1; return Some(i); } "
      "C iterator() { return C(0); } }\n"
      "int main() { C c = C(0); int s = 0; for x in c { s = s + x; } "
      "return s - 6; }\n");
  CHECK(!with_iterator.diag.has_errors());
  CHECK(!with_iterator.verify().has_value());
  Lowered option_without_current(
      "struct C { int i; C(int x) { i = x; } Option<int> next() { return Some(i); } }\n"
      "int main() { C c = C(1); int s = 0; for x in c { s = s + x; } return 0; }\n");
  CHECK(!option_without_current.diag.has_errors());
  Lowered missing_current(
      "struct C { bool next() { return false; } }\n"
      "int main() { C c = C(); for x in c { } return 0; }\n");
  CHECK(missing_current.diag.has_errors());
  Lowered ref_value(
      "struct C { int i; C(int x) { i = x; } bool next() { return false; } "
      "int current() { return i; } }\n"
      "int main() { C c = C(0); for ref x in c { } return 0; }\n");
  CHECK(ref_value.diag.has_errors());
}

MU_TEST(hir, lowers_dynamic_array_literals) {
  Lowered lowered(
      "int main() { int[] a = [1, 2, 3]; if a.length() != 3 { return 1; } "
      "return a[0] + a[1] + a[2] - 6; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, iterates_user_containers) {
  Lowered good(
      "struct A { int[3] d; int length() const { return 3; } "
      "ref int operator[](isize i) { return d[i]; } }\n"
      "int main() { A a = {[1, 2, 3]}; int s = 0; for x in a { s = s + x; }\n"
      "// SAFETY: A owns its inline storage; the loop cannot reallocate it.\n"
      "unsafe { for ref y in a { s = s + y; } } return s - 12; }\n");
  CHECK(!good.diag.has_errors());
  CHECK(!good.verify().has_value());
  Lowered no_index(
      "struct A { int v; int length() const { return 1; } }\n"
      "int main() { A a = A(1); for x in a { } return 0; }\n");
  CHECK(no_index.diag.has_errors());
  Lowered ref_value(
      "struct A { int[1] d; int length() const { return 1; } "
      "int operator[](isize i) const { return d[i]; } }\n"
      "int main() { A a = {[1]}; for ref x in a { } return 0; }\n");
  CHECK(ref_value.diag.has_errors());
}

MU_TEST(hir, lowers_dynamic_interface_arrays) {
  Lowered lowered(
      "interface I { int f() const; }\n"
      "class C : I { int v; C(int x) { v = x; } int f() const { return v; } }\n"
      "int main() { C a = new C(1); C b = new C(2); I[] xs = new I[2]; "
      "xs[0] = a; xs[1] = b; return xs[0].f() + xs[1].f() - 3; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, indexes_dynamic_interfaces) {
  Lowered good(
      "interface I { int operator[](isize i) const; }\n"
      "class C : I { int v; C(int x) { v = x; } "
      "int operator[](isize i) const { return v; } }\n"
      "int main() { C c = new C(5); I i = c; return i[0] - 5; }\n");
  CHECK(!good.diag.has_errors());
  CHECK(!good.verify().has_value());
  Lowered ref_good(
      "interface I { ref int operator[](isize i); }\n"
      "class C : I { int v; C(int x) { v = x; } "
      "ref int operator[](isize i) { return v; } }\n"
      "int main() { C c = new C(5); I i = c; "
      "// SAFETY: i is live\n unsafe { i[0] = 9; return i[0] - 9; } }\n");
  CHECK(!ref_good.diag.has_errors());
  CHECK(!ref_good.verify().has_value());
  Lowered ref_unsafe(
      "interface I { ref int operator[](isize i); }\n"
      "class C : I { int v; C(int x) { v = x; } "
      "ref int operator[](isize i) { return v; } }\n"
      "int main() { C c = new C(5); I i = c; i[0] = 9; return 0; }\n");
  CHECK(ref_unsafe.diag.has_errors());
}

MU_TEST(hir, lowers_range_for_in) {
  Lowered good(
      "int main() { int s = 0; for x in 1..4 { s = s + x; } "
      "for x in 1..=3 { s = s + x; } for x in 0..6 step 2 { s = s + x; } "
      "return s - 18; }\n");
  CHECK(!good.diag.has_errors());
  CHECK(!good.verify().has_value());
  Lowered ref_range(
      "int main() { for ref x in 1..4 { } return 0; }\n");
  CHECK(ref_range.diag.has_errors());
  Lowered bool_range(
      "int main() { for x in true..false { } return 0; }\n");
  CHECK(bool_range.diag.has_errors());
}

MU_TEST(hir, extends_conformance) {
  Lowered good(
      "interface I { int f() const; }\n"
      "class C { int v; C() { v = 5; } int f() const { return v; } }\n"
      "extend C with I;\n"
      "int main() { C c = new C(); I ci = c; return ci.f() - 5; }\n");
  CHECK(!good.diag.has_errors());
  CHECK(!good.verify().has_value());
  Lowered bad_target(
      "interface I { int f() const; }\nextend int with I;\n"
      "int main() { return 0; }\n");
  CHECK(bad_target.diag.has_errors());
  Lowered duplicate(
      "interface I { int f() const; }\n"
      "class C { C() { } int f() const { return 0; } }\n"
      "extend C with I;\nextend C with I;\n"
      "int main() { return 0; }\n");
  CHECK(duplicate.diag.has_errors());
}

MU_TEST(hir, rejects_mutable_ref_return_from_const_methods) {
  Lowered bad(
      "struct S { int v; ref int f() const { return v; } } "
      "int main() { return 0; }");
  CHECK(bad.diag.has_errors());
  Lowered good(
      "struct S { int v; const ref int f() const { return v; } } "
      "int main() { return 0; }");
  CHECK(!good.diag.has_errors());
}

MU_TEST(hir, lowers_default_arguments) {
  Lowered good(
      "int add(int a, int b = 2) { return a + b; } "
      "struct S { int v; int get(int x = 4) const { return v + x; } } "
      "int main() { S s = S(1); return add(1) + s.get() - 8; }");
  CHECK(!good.diag.has_errors());
  CHECK(!good.verify().has_value());
  Lowered nontrailing(
      "int f(int a = 1, int b) { return a + b; } "
      "int main() { return 0; }");
  CHECK(nontrailing.diag.has_errors());
  Lowered ref_default(
      "int f(ref int a = 1) { return 0; } "
      "int main() { return 0; }");
  CHECK(ref_default.diag.has_errors());
  Lowered constructor(
      "class C { C(int x = 1) { } } "
      "int main() { return 0; }");
  CHECK(constructor.diag.has_errors());
  Lowered interface(
      "interface I { int f(int x = 1); } "
      "int main() { return 0; }");
  CHECK(interface.diag.has_errors());
  Lowered nonconstant(
      "int g() { return 1; } int f(int x = g()) { return x; } "
      "int main() { return 0; }");
  CHECK(nonconstant.diag.has_errors());
}

MU_TEST(hir, requires_complete_manual_lifecycle) {
  Lowered dtor_only(
      "struct S { int v; ~S() { } }\nint main() { return 0; }\n");
  CHECK(dtor_only.diag.has_errors());
  Lowered exempt(
      "nocopy nomove struct S { int v; ~S() { } }\nint main() { return 0; }\n");
  CHECK(!exempt.diag.has_errors());
  Lowered partial(
      "struct S { int v; ~S() { } "
      "S(const ref S o) { v = o.v; } "
      "void operator=(const ref S o) { v = o.v; } }\n"
      "int main() { return 0; }\n");
  CHECK(partial.diag.has_errors());
}

MU_TEST(hir, lowers_variant_payload_refs) {
  Lowered good(
      "variant V { A int; B; }\n"
      "int main() { V v = V.A(3); match v { A(ref x): { x = 5; } B: { } } "
      "match v { A(x): { return x - 5; } B: { return 1; } } }\n");
  CHECK(!good.diag.has_errors());
  CHECK(!good.verify().has_value());
  Lowered const_write(
      "variant V { A int; B; }\n"
      "int main() { V v = V.A(3); match v { "
      "A(const ref x): { x = 5; } B: { } } return 0; }\n");
  CHECK(const_write.diag.has_errors());
  Lowered rvalue(
      "variant V { A int; B; }\n"
      "int main() { match V.A(3) { A(ref x): { x = 5; } B: { } } return 0; }\n");
  CHECK(rvalue.diag.has_errors());
}

MU_TEST(hir, declares_unsafe_unit_variables) {
  Lowered good(
      "unsafe int counter;\n"
      "int main() { // SAFETY: test global\n unsafe { counter = 5; return counter - 5; } }\n");
  CHECK(!good.diag.has_errors());
  CHECK(!good.verify().has_value());
  Lowered unsafe_read(
      "unsafe int counter;\nint main() { return counter; }\n");
  CHECK(unsafe_read.diag.has_errors());
  Lowered non_unsafe(
      "int counter;\nint main() { return 0; }\n");
  CHECK(non_unsafe.diag.has_errors());
  Lowered non_pod(
      "class C { int v; C() { v = 0; } }\nunsafe C global;\n"
      "int main() { return 0; }\n");
  CHECK(non_pod.diag.has_errors());
  Lowered static_member(
      "struct S { int x; int get() const { return x; } }\n"
      "unsafe S g;\n"
      "int read() { // SAFETY: test global\n unsafe { return g.get() + g.x; } }\n"
      "int main() { return read(); }\n");
  CHECK(!static_member.diag.has_errors());
  CHECK(!static_member.verify().has_value());
  CHECK(Lowered(
            "struct S { int x; int get() const { return x; } }\n"
            "unsafe S g;\n"
            "int main() { return g.get(); }\n")
            .reports(muc::DiagId::UnsafeUnitVarAccess));
  CHECK(Lowered(
            "struct S { int x; int get() const { return x; } }\n"
            "unsafe S g;\n"
            "int main() { return g.x; }\n")
            .reports(muc::DiagId::UnsafeUnitVarAccess));
}

MU_TEST(hir, lowers_runtime_unit_initializers) {
  Lowered good(
      "unsafe int a = 5;\nconst byte* p = null;\n"
      "int main() { // SAFETY: test global\n"
      " unsafe { return a - 5; } }\n");
  CHECK(!good.diag.has_errors());
  CHECK(!good.verify().has_value());
  Lowered position(
      "int init_value() { return 1; }\n"
      "unsafe int a = init_value();\nuse std.mem;\nint main() { return 0; }\n");
  CHECK(position.reports(muc::DiagId::UnitInitPosition));
  Lowered forward(
      "unsafe int a = read_b();\n"
      "int read_b() { // SAFETY: test global\n unsafe { return b; } }\n"
      "int init_b() { return 1; }\n"
      "unsafe int b = init_b();\nint main() { return 0; }\n");
  CHECK(forward.reports(muc::DiagId::UnitInitForwardDependency));
  Lowered parallel(
      "int work() { para { { int x = 1; } { int y = 2; } } return 1; }\n"
      "unsafe int a = work();\nint main() { return 0; }\n");
  CHECK(parallel.reports(muc::DiagId::UnitInitParallel));
  const muc::TargetInfo arm64 = muc::parse_target("aarch64-unknown-linux-gnu").value();
  Lowered parallel_expr_sequential(
      "int work() { int[2] r = para { { 1 } { 2 } }; return r[0] + r[1]; }\n"
      "unsafe int a = work();\nint main() { return 0; }\n",
      arm64);
  CHECK(parallel_expr_sequential.reports(muc::DiagId::UnitInitParallel));
}

MU_TEST(hir, lowers_static_unit_data) {
  Lowered good(
      "const int[3] T = [1, 2, 3];\n"
      "const auto A = [4, 5];\n"
      "const auto N = 2;\n"
      "unsafe int[2] V = [6, 7];\n"
      "int main() { // SAFETY: test globals\n"
      " unsafe { V[0] = 8; return T[2] + A[1] + N + V[0] - 18; } }\n");
  CHECK(!good.diag.has_errors());
  CHECK(!good.verify().has_value());
  bool saw_bytes = false;
  for (const auto& global : good.unit.defined_globals) {
    if (global.initializer.kind == muc::hir::GlobalInitializer::Kind::Bytes) saw_bytes = true;
  }
  CHECK(saw_bytes);
  // Static data is not a runtime unit object: it may precede `use` and avoids init order.
  Lowered positioned(
      "const int[2] T = [1, 2];\nuse std.mem;\nint main() { return T[0] - 1; }\n");
  CHECK(!positioned.diag.has_errors());
  Lowered write_const(
      "const int[2] T = [1, 2];\nint main() { T[0] = 3; return 0; }\n");
  CHECK(write_const.diag.has_errors());
}

MU_TEST(hir, lowers_unit_constants) {
  Lowered good(
      "const int N = 4;\nconst int M = N * 2;\nconst bool B = M == 8;\n"
      "int main() { int[M] a = []; if a.length() != 8 { return 1; } "
      "return N - 4; }\n");
  CHECK(!good.diag.has_errors());
  CHECK(!good.verify().has_value());
  Lowered nonconstant(
      "int f() { return 1; }\nconst int X = f();\n"
      "int main() { return X; }\n");
  CHECK(nonconstant.diag.has_errors());
  Lowered duplicate(
      "const int X = 1;\nconst int X = 2;\n"
      "int main() { return X; }\n");
  CHECK(duplicate.diag.has_errors());
  Lowered mismatch(
      "const int X = 1.5;\nint main() { return X; }\n");
  CHECK(mismatch.diag.has_errors());
  Lowered string_constant(
      "const String S = \"hi\";\n"
      "int main() { if S.length() != 2 { return 1; } return 0; }\n");
  CHECK(!string_constant.diag.has_errors());
  CHECK(!string_constant.verify().has_value());
  Lowered string_mismatch(
      "const int X = \"hi\";\nint main() { return X; }\n");
  CHECK(string_mismatch.diag.has_errors());
  // Manifest values hold signed 64-bit mathematical values; the literal must carry
  // the 32-bit bit pattern of the declared type, not a sign-extended 64-bit value.
  Lowered negative(
      "const int NEG = -1;\nint main() { return NEG; }\n");
  CHECK(!negative.diag.has_errors());
  const auto* negative_literal =
      std::get_if<muc::hir::HirIntLiteral>(&negative.unit.expr(negative.first_return().value).data);
  CHECK(negative_literal != nullptr);
  if (negative_literal != nullptr) CHECK_EQ(negative_literal->value, 0xFFFFFFFFull);
  Lowered minimum(
      "const int MIN = -2147483647 - 1;\nint main() { return MIN; }\n");
  CHECK(!minimum.diag.has_errors());
  const auto* minimum_literal =
      std::get_if<muc::hir::HirIntLiteral>(&minimum.unit.expr(minimum.first_return().value).data);
  CHECK(minimum_literal != nullptr);
  if (minimum_literal != nullptr) CHECK_EQ(minimum_literal->value, 0x80000000ull);
}

MU_TEST(hir, enforces_nocopy_nomove) {
  Lowered good(
      "nocopy struct A { int v; }\n"
      "nomove struct N { int v; }\n"
      "int main() { A a = A(1); A b = move a; b = A(2); N n = N(3); N m = n; "
      "return b.v + m.v - 5; }\n");
  CHECK(!good.diag.has_errors());
  Lowered copy(
      "nocopy struct A { int v; }\n"
      "int main() { A a = A(1); A b = a; return 0; }\n");
  CHECK(copy.diag.has_errors());
  Lowered move(
      "nomove struct N { int v; }\n"
      "int main() { N n = N(1); N m = move n; return 0; }\n");
  CHECK(move.diag.has_errors());
  Lowered argument(
      "nocopy struct A { int v; }\n"
      "void f(A x) { }\n"
      "int main() { A a = A(1); f(move a); return 0; }\n");
  CHECK(!argument.diag.has_errors());
  Lowered argument_copy(
      "nocopy struct A { int v; }\n"
      "void f(A x) { }\n"
      "int main() { A a = A(1); f(a); return 0; }\n");
  CHECK(argument_copy.diag.has_errors());
  Lowered return_move(
      "nocopy struct A { int v; }\n"
      "A f(A x) { return move x; }\n"
      "int main() { A a = A(1); A b = f(move a); return b.v - 1; }\n");
  CHECK(!return_move.diag.has_errors());
  Lowered return_copy(
      "nocopy struct A { int v; }\n"
      "A f(A x) { return x; }\n"
      "int main() { A a = A(1); return 0; }\n");
  CHECK(!return_copy.diag.has_errors());
  CHECK(!return_copy.verify().has_value());
  Lowered return_const(
      "nocopy struct A { int v; }\n"
      "A f() { const A local = A(1); return local; }\n"
      "int main() { return 0; }\n");
  CHECK(return_const.diag.has_errors());
}

MU_TEST(hir, lowers_multidimensional_static_arrays) {
  Lowered lowered(
      "int main() { int[2][3] m = []; m[0][1] = 5; "
      "if m[1][2] != 0 { return 1; } return m[0][1] - 5; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  Lowered user_operator(
      "struct S { int[2][2] d; ref int operator[](isize i, isize j) { return d[i][j]; } }\n"
      "int main() { S s = {}; s[0, 1] = 5; return s[0, 1] - 5; }\n");
  CHECK(!user_operator.diag.has_errors());
  CHECK(!user_operator.verify().has_value());
  Lowered interface_operator(
      "interface I { ref int operator[](isize i, isize j); }\n"
      "class C : I { int[2][2] d; "
      "ref int operator[](isize i, isize j) { return d[i][j]; } }\n"
      "int main() { C c = new C(); I i = c; "
      "// SAFETY: i is live\n unsafe { i[0, 1] = 5; return i[0, 1] - 5; } }\n");
  CHECK(!interface_operator.diag.has_errors());
  CHECK(!interface_operator.verify().has_value());
  Lowered row_reference(
      "int main() { int[2][2] m = []; for ref row in m { row[0] = 1; } return 0; }\n");
  CHECK(!row_reference.diag.has_errors());
  CHECK(!row_reference.verify().has_value());
  Lowered row_iteration(
      "int main() { int[2][2] m = []; for x in m { } return 0; }\n");
  CHECK(!row_iteration.diag.has_errors());
  CHECK(!row_iteration.verify().has_value());
}

MU_TEST(hir, lowers_static_array_copies) {
  Lowered lowered(
      "int sum(int[4] row) { return row[0]; }\n"
      "int[4] make() { int[4] r = []; return r; }\n"
      "struct S { int[3] v; }\n"
      "int main() { int[2][4] a = []; int[2][4] b = a; b = a; "
      "int[4] r = make(); int[4] s = a[0]; int t = sum(a[1]); "
      "S x = {}; int[3] r3 = []; x.v = r3; "
      "for row in a { t += row[0]; } return t + s[0]; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  Lowered not_copyable(
      "nocopy struct R { int v; }\n"
      "int main() { R[2] a = []; R[2] b = a; return 0; }\n");
  CHECK(not_copyable.reports(muc::DiagId::SemaUnsupported));

  Lowered extern_param(
      "extern int sum4(int[4] row);\nint main() { return 0; }\n");
  CHECK(extern_param.reports(muc::DiagId::SemaUnsupported));

  Lowered extern_return(
      "extern int[4] make4();\nint main() { return 0; }\n");
  CHECK(extern_return.reports(muc::DiagId::SemaUnsupported));

  Lowered large(
      "int main() { int[100] a = []; int[100] b = a; return 0; }\n");
  CHECK(large.reports(muc::DiagId::HintLargeArrayCopy));

  Lowered pod(
      "struct S { int[3] v; }\n"
      "void p<T>(T x) where T: is_pod(T) { }\n"
      "int main() { S s = {}; p(s); return 0; }\n");
  CHECK(!pod.diag.has_errors());
}

MU_TEST(hir, accepts_layout_safety_predicates) {
  Lowered lowered(
      "struct S { int[3] v; }\n"
      "union U { int[2] a; }\n"
      "void ps<T>(T x) where T: packed_safe(T) { }\n"
      "void us<T>(T x) where T: union_member_safe(T) { }\n"
      "int main() { S s = {}; U u = {}; ps(s); us(u); ps(u); return 0; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, hints_union_without_zero_value) {
  Lowered bad(
      "enum E { A = 1, B = 2 }\n"
      "union U { E e; }\n"
      "int main() { U u = {}; return 0; }\n");
  CHECK(bad.reports(muc::DiagId::HintUnionNoZeroValue));

  Lowered good(
      "enum E { A = 0, B = 1 }\n"
      "union U { E e; }\n"
      "int main() { U u = {}; return 0; }\n");
  CHECK(!good.reports(muc::DiagId::HintUnionNoZeroValue));
}

MU_TEST(hir, computes_type_predicates) {
  Lowered good(
      "struct S { int v; }\n"
      "void c<T>(T x) where T: copyable(T) { } void m<T>(T x) where T: movable(T) { }\n"
      "int main() { S s = S(1); c(s); m(s); return 0; }\n");
  CHECK(!good.diag.has_errors());
  Lowered not_copyable(
      "nocopy nomove struct M { ~M() { } }\n"
      "void c<T>(T x) where T: copyable(T) { }\n"
      "int main() { M m = M(); c(m); return 0; }\n");
  CHECK(not_copyable.diag.has_errors());
  Lowered not_movable(
      "nocopy nomove struct M { ~M() { } }\n"
      "void m<T>(T x) where T: movable(T) { }\n"
      "int main() { M v = M(); m(v); return 0; }\n");
  CHECK(not_movable.diag.has_errors());
  Lowered no_default(
      "nocopy nomove struct M { ~M() { } }\n"
      "void d<T>(T x) where T: has_default(T) { }\n"
      "int main() { M v = M(); d(v); return 0; }\n");
  CHECK(no_default.diag.has_errors());
  Lowered pod(
      "struct S { int v; }\n"
      "void p<T>(T x) where T: is_pod(T) { }\n"
      "int main() { S s = S(1); p(s); p(3); return 0; }\n");
  CHECK(!pod.diag.has_errors());
  Lowered hook_not_pod(
      "nocopy nomove struct M { ~M() { } }\n"
      "void p<T>(T x) where T: is_pod(T) { }\n"
      "int main() { M m = M(); p(m); return 0; }\n");
  CHECK(hook_not_pod.diag.has_errors());
  Lowered array_not_pod(
      "void p<T>(T x) where T: is_pod(T) { }\n"
      "int main() { int[] a = [1]; p(a); return 0; }\n");
  CHECK(array_not_pod.diag.has_errors());
  Lowered class_default(
      "class C { int v; C() { v = 0; } }\n"
      "void d<T>(T x) where T: has_default(T) { }\n"
      "int main() { C c = new C(); d(c); return 0; }\n");
  CHECK(!class_default.diag.has_errors());
  Lowered class_no_default(
      "class C { int v; C(int x) { v = x; } }\n"
      "void d<T>(T x) where T: has_default(T) { }\n"
      "int main() { C c = new C(1); d(c); return 0; }\n");
  CHECK(class_no_default.diag.has_errors());
  Lowered interface_no_default(
      "interface I { int f() const; }\n"
      "class C : I { int v; C() { v = 0; } int f() const { return v; } }\n"
      "void d<T>(T x) where T: has_default(T) { }\n"
      "int main() { C c = new C(); I i = c; d(i); return 0; }\n");
  CHECK(interface_no_default.diag.has_errors());
  Lowered nothrow_pod(
      "struct S { int v; }\n"
      "void a<T>(T x) where T: nothrow_moveable(T) { }\n"
      "void b<T>(T x) where T: nothrow_default(T) { }\n"
      "void c<T>(T x) where T: nothrow_assignable(T) { }\n"
      "int main() { S s = S(1); a(s); b(s); c(s); return 0; }\n");
  CHECK(!nothrow_pod.diag.has_errors());
  Lowered nothrow_manual(
      "struct M { int v; M(int x) noexcept { v = x; } ~M() noexcept { } "
      "M(const ref M o) noexcept { v = o.v; } "
      "void operator=(const ref M o) noexcept { v = o.v; } "
      "M(move M o) noexcept { v = o.v; } "
      "void operator=(move M o) noexcept { v = o.v; } }\n"
      "void a<T>(T x) where T: nothrow_moveable(T) { }\n"
      "void c<T>(T x) where T: nothrow_assignable(T) { }\n"
      "int main() { M m = M(1); a(m); c(m); return 0; }\n");
  CHECK(!nothrow_manual.diag.has_errors());
  Lowered nothrow_nomove(
      "nocopy nomove struct S { int v; }\n"
      "void c<T>(T x) where T: nothrow_assignable(T) { }\n"
      "int main() { S s = S(1); c(s); return 0; }\n");
  CHECK(nothrow_nomove.diag.has_errors());
  Lowered throwing_manual(
      "struct M { int v; M(int x) { v = x; } ~M() { } "
      "M(const ref M o) { v = o.v; } "
      "void operator=(const ref M o) { v = o.v; } "
      "M(move M o) { v = o.v; } "
      "void operator=(move M o) { v = o.v; } }\n"
      "void a<T>(T x) where T: nothrow_moveable(T) { }\n"
      "int main() { M m = M(1); a(m); return 0; }\n");
  CHECK(throwing_manual.diag.has_errors());
  Lowered value_reference(
      "struct S { int v; }\n"
      "void v<T>(T x) where T: is_value(T) { }\n"
      "void r<T>(T x) where T: is_reference(T) { }\n"
      "int main() { S s = S(1); v(s); int[] a = [1]; r(a); return 0; }\n");
  CHECK(!value_reference.diag.has_errors());
  Lowered array_not_value(
      "void v<T>(T x) where T: is_value(T) { }\n"
      "int main() { int[] a = [1]; v(a); return 0; }\n");
  CHECK(array_not_value.diag.has_errors());
  Lowered capabilities(
      "struct S { int v; }\n"
      "struct P { int* p; }\n"
      "void s<T>(T x) where T: sendable(T) { }\n"
      "void h<T>(T x) where T: shareable(T) { }\n"
      "int main() { S a = S(1); P p = P(null); s(a); h(a); s(p); h(p); return 0; }\n");
  CHECK(!capabilities.diag.has_errors());
  Lowered class_not_sendable(
      "class C { int v; C() { v = 0; } }\n"
      "void s<T>(T x) where T: sendable(T) { }\n"
      "int main() { C c = new C(); s(c); return 0; }\n");
  CHECK(class_not_sendable.diag.has_errors());
  Lowered array_not_shareable(
      "void h<T>(T x) where T: shareable(T) { }\n"
      "int main() { int[] a = [1]; h(a); return 0; }\n");
  CHECK(array_not_shareable.diag.has_errors());
}

MU_TEST(hir, tracks_partial_moves_of_elements) {
  Lowered good(
      "int main() { int[2] a = [1, 2]; int x = move a[0]; "
      "if a[1] != 2 { return 1; } a[0] = 3; return a[0] + x - 4; }\n");
  CHECK(!good.diag.has_errors());
  CHECK(!good.verify().has_value());
  Lowered same_element(
      "int main() { int[2] a = [1, 2]; int x = move a[0]; return a[0]; }\n");
  CHECK(same_element.diag.has_errors());
}

MU_TEST(hir, moves_class_handles_without_extra_retain) {
  Lowered lowered(
      "class C { int* flag; C(int* f) { flag = f; } "
      "~C() { // SAFETY: flag is live\n unsafe { *flag = *flag + 1; } } }\n"
      "int move_init(int* f) { C a = new C(f); C b = move a; return 0; }\n"
      "int move_assign(int* f) { C a = new C(f); C b = null; b = move a; return 0; }\n"
      "int main() { int flag = 0; move_init(&flag); flag = 0; "
      "move_assign(&flag); return flag - 1; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, moves_class_handles_through_returns_and_args) {
  Lowered lowered(
      "class C { int v; C(int x) { v = x; } }\n"
      "C make_move(int* f) { C a = new C(1); return move a; }\n"
      "void consume(C value) { }\n"
      "int run_it(int* f) { C b = make_move(f); C c = new C(2); consume(move c); return 0; }\n"
      "int main() { int f = 0; return run_it(&f); }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, rejects_self_move) {
  Lowered lowered(
      "class C { int v; C(int x) { v = x; } }\n"
      "int main() { C a = new C(1); a = move a; return 0; }\n");
  CHECK(lowered.diag.has_errors());
}

MU_TEST(hir, lowers_interface_and_generic_ref_returns) {
  Lowered interface_ref(
      "interface I { ref int get(); }\n"
      "class C : I { int v; C(int x) { v = x; } ref int get() { return v; } }\n"
      "int main() { C c = new C(5); I i = c; "
      "// SAFETY: i is live\n unsafe { return i.get() - 5; } }\n");
  CHECK(!interface_ref.diag.has_errors());
  CHECK(!interface_ref.verify().has_value());
  Lowered generic_ref(
      "ref int first<T>(ref int x, T y) { return x; }\n"
      "struct B { int v; B(int x) { v = x; } ref int get<T>(T d) { return v; } }\n"
      "int main() { int a = 3; if first(a, 1) != 3 { return 1; } "
      "B b = B(4); return b.get(0) - 4; }\n");
  CHECK(!generic_ref.diag.has_errors());
  CHECK(!generic_ref.verify().has_value());
  Lowered unsafe_required(
      "interface I { ref int get(); }\n"
      "class C : I { int v; C(int x) { v = x; } ref int get() { return v; } }\n"
      "int main() { C c = new C(5); I i = c; return i.get() - 5; }\n");
  CHECK(unsafe_required.diag.has_errors());
}

MU_TEST(hir, lowers_type_parameter_zero_values) {
  Lowered lowered(
      "struct S { int v; }\n"
      "T zero<T>() { return T(); }\n"
      "int main() { int i = zero<int>(); S s = zero<S>(); return i + s.v; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, compares_class_handles_with_null) {
  Lowered lowered(
      "class C { int v; C(int x) { v = x; } }\n"
      "int main() { C c = null; if c == null { return 0; } return 1; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_ref_returns) {
  Lowered lowered(
      "ref int first(ref int x) { return x; }\n"
      "struct S { int v; ref int get() { return v; } "
      "const ref int peek() const { return v; } }\n"
      "int main() { int a = 3; if first(a) != 3 { return 1; } "
      "S s = S(4); if s.get() != 4 { return 2; } return s.peek() - 4; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, rejects_ref_return_roots) {
  Lowered local(
      "ref int f() { int x = 1; return x; }\n"
      "int main() { return 0; }\n");
  CHECK(local.diag.has_errors());
  Lowered value_param(
      "ref int f(int x) { return x; }\n"
      "int main() { return 0; }\n");
  CHECK(value_param.diag.has_errors());
  Lowered multiple_params(
      "ref int f(ref int a, ref int b) { return a; }\n"
      "int main() { int x = 1; int y = 2; return f(x, y); }\n");
  CHECK(multiple_params.diag.has_errors());
}

MU_TEST(hir, lowers_ref_params_as_pointers) {
  Lowered lowered(
      "void bump(ref int x) { x = x + 1; }\n"
      "int read(const ref int x) { return x; }\n"
      "struct C { int step; void add(ref int x) { x = x + step; } }\n"
      "int main() { int a = 1; bump(a); if read(a) != 2 { return 1; } "
      "C c = C(3); c.add(a); return a - 5; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("x: int*") != std::string_view::npos);
}

MU_TEST(hir, rejects_ref_param_misuse) {
  Lowered const_write(
      "void set(const ref int x) { x = 1; }\n"
      "int main() { int a = 0; set(a); return 0; }\n");
  CHECK(const_write.diag.has_errors());
  Lowered not_lvalue(
      "void bump(ref int x) { x = x + 1; }\n"
      "int main() { bump(1); return 0; }\n");
  CHECK(not_lvalue.diag.has_errors());
}

MU_TEST(hir, lowers_static_operators_and_derives_comparisons) {
  Lowered lowered(
      "struct S { int v; "
      "static S operator+(const ref S left, const ref S right) { return S(left.v + right.v); } "
      "static bool operator==(const ref S left, const ref S right) { return left.v == right.v; } "
      "static bool operator<(const ref S left, const ref S right) { return left.v < right.v; } "
      "void operator+=(const ref S other) { v = v + other.v; } }\n"
      "int main() { S a = S(1); S b = S(2); S c = a + b; "
      "if a != b { return 1; } if not (b > a) { return 2; } "
      "if not (a <= b) or not (b >= a) { return 3; } "
      "a += b; return c.v - 3; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  const std::string dump = std::string(lowered.dump());
  CHECK(dump.find("__sop_add_") != std::string::npos);
  CHECK(dump.find("__op_add_assign_") != std::string::npos);
  CHECK(dump.find("__sop_lt_") != std::string::npos);
}

MU_TEST(hir, derives_compound_assignment_from_static_binary_operator) {
  Lowered lowered(
      "struct S { int v; "
      "static S operator+(const ref S left, const ref S right) { return S(left.v + right.v); } }\n"
      "int main() { S a = S(1); S b = S(2); a += b; return a.v - 3; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("__sop_add_") != std::string_view::npos);
  CHECK(lowered.dump().find("__op_add_assign_") == std::string_view::npos);
}

MU_TEST(hir, rejects_invalid_operator_shapes) {
  Lowered non_const(
      "struct S { int v; "
      "static S operator+(const ref S left, const ref S right) const { return S(0); } }\n"
      "int main() { return 0; }\n");
  CHECK(non_const.diag.has_errors());
  Lowered bad_compare(
      "struct S { int v; "
      "static int operator<(const ref S left, const ref S right) { return 1; } }\n"
      "int main() { return 0; }\n");
  CHECK(bad_compare.diag.has_errors());
  Lowered const_compound(
      "struct S { int v; void operator+=(const ref S other) const { } }\n"
      "int main() { return 0; }\n");
  CHECK(const_compound.diag.has_errors());
  Lowered duplicate(
      "struct S { int v; "
      "static S operator+(const ref S left, const ref S right) { return S(0); } "
      "static S operator+(const ref S left, const ref S right) { return S(0); } }\n"
      "int main() { return 0; }\n");
  CHECK(duplicate.diag.has_errors());
}

MU_TEST(hir, lowers_weak_class_fields) {
  Lowered good(
      "class Box { int v; Box(int x) { v = x; } int get() const { return v; } }\n"
      "class Holder { weak Box b; Holder(Box x) { b = x; } "
      "Option<Box> peek() const { return b.upgrade(); } }\n"
      "int main() { Box b = new Box(7); Holder h = new Holder(b); "
      "match h.peek() { Some(x): { return x.get() - 7; } None: { return 1; } } }\n");
  CHECK(!good.diag.has_errors());
  CHECK(!good.verify().has_value());
  CHECK(good.dump().find("weak-upgrade") != std::string_view::npos);
  Lowered bad(
      "class Box { int v; Box(int x) { v = x; } }\n"
      "struct S { weak Box b; }\n"
      "int main() { return 0; }\n");
  CHECK(bad.diag.has_errors());
}

MU_TEST(hir, lowers_weak_capture_and_rejects_non_class) {
  Lowered good(
      "class C { int v; C(int x) { v = x; } }\n"
      "delegate (int) => int make(C c) { return lambda [weak c](int x) => x; }\n"
      "int main() { return 0; }\n");
  CHECK(!good.diag.has_errors());
  CHECK(!good.verify().has_value());
  CHECK(good.dump().find("weak-bind") == std::string_view::npos);
  Lowered bad(
      "struct S { int v; }\n"
      "delegate (int) => int make(S s) { return lambda [weak s](int x) => x; }\n"
      "int main() { return 0; }\n");
  CHECK(bad.diag.has_errors());
}

MU_TEST(hir, lowers_user_index_operator) {
  Lowered lowered(
      "struct Buf { int a; int b; "
      "int operator[](isize i) const { return if i == 0 { a } else { b }; } }\n"
      "int main() { Buf b = Buf(7, 9); return b[0] + b[1] - 16; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("__op_index_") != std::string_view::npos);
}

MU_TEST(hir, rejects_index_assignment_to_user_operator) {
  Lowered lowered(
      "struct Buf { int a; int operator[](isize i) const { return a; } }\n"
      "int main() { Buf b = Buf(7); b[0] = 1; return 0; }\n");
  CHECK(lowered.diag.has_errors());
}

MU_TEST(hir, checks_interface_operator_conformance) {
  Lowered good(
      "interface IAdd { static Self operator+(Self left, Self right); }\n"
      "struct V : IAdd { int v; "
      "static V operator+(const ref V left, const ref V right) { return V(left.v + right.v); } }\n"
      "int main() { V a = V(1); V b = V(2); return (a + b).v - 3; }\n");
  CHECK(!good.diag.has_errors());
  CHECK(!good.verify().has_value());
  Lowered bad(
      "interface IAdd { static Self operator+(Self left, Self right); }\n"
      "struct W : IAdd { int v; }\n"
      "int main() { return 0; }\n");
  CHECK(bad.diag.has_errors());
}

MU_TEST(hir, lowers_operator_on_constrained_type_parameter) {
  Lowered lowered(
      "interface IAdd { static Self operator+(Self left, Self right); }\n"
      "struct V : IAdd { int v; "
      "static V operator+(const ref V left, const ref V right) { return V(left.v + right.v); } }\n"
      "T twice<T>(T a, T b) where T: IAdd { return a + b; }\n"
      "int main() { V c = twice(V(1), V(2)); return c.v - 3; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_default_interface_operator) {
  Lowered lowered(
      "interface INeg { Self negate() const; "
      "Self operator-() const { return negate(); } }\n"
      "struct V : INeg { int v; V negate() const { return V(-v); } }\n"
      "int main() { V a = V(1); V b = -a; return b.v + 1; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("__op_sub_") != std::string_view::npos);
}

MU_TEST(hir, rejects_missing_operator) {
  Lowered lowered(
      "struct S { int v; }\n"
      "int main() { S a = S(1); S b = S(2); S c = a + b; return 0; }\n");
  CHECK(lowered.diag.has_errors());
}

MU_TEST(hir, instantiates_generic_classes_and_explicit_arguments) {
  Lowered lowered(
      "class Box<T> { T v; Box(T x) { v = x; } T get() const { return v; } "
      "void set(T x) { v = x; } }\n"
      "T max<T>(T a, T b) { return if a > b { a } else { b }; }\n"
      "int main() { Box<int> b = Box<int>(5); b.set(7); "
      "Box<long> l = Box<long>(9L); int m = max<int>(3, 4); "
      "return b.get() + (l.get() as int) + m - 20; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  CHECK(Lowered("T max<T>(T a, T b) { return if a > b { a } else { b }; }\n"
                "int main() { return max<int, long>(3, 4L); }\n")
            .reports(muc::DiagId::SemaArgumentCount));
}

MU_TEST(hir, checks_self_in_interfaces) {
  Lowered lowered(
      "interface Chain { Self identity(); }\n"
      "class Node : Chain { int v; Node(int x) { v = x; } "
      "Node identity() { return this; } }\n"
      "interface Clone { Self clone() const; "
      "Self twice() const { return this.clone(); } }\n"
      "class C : Clone { int v; C(int x) { v = x; } "
      "C clone() const { return new C(v); } }\n"
      "int main() { Node n = new Node(3); Node m = n.identity(); "
      "C c = new C(2); C d = c.twice(); return m.v - 3 + d.v - 2; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  CHECK(!Lowered("interface I { Self clone() const; }\n"
                 "class C : I { C() {} C clone() const { return new C(); } }\n"
                 "int main() { C c = new C(); I d = c; return 0; }\n")
             .diag.has_errors());
}

MU_TEST(hir, folds_static_array_length) {
  Lowered lowered(
      "int sum(const ref int[3] a) { return (a.length() as int) - 3; }\n"
      "int main() { int[4] a = [1, 2, 3, 4]; int[3] b = [5, 6, 7]; "
      "return (a.length() as int) - 4 + sum(b); }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, instantiates_user_generic_methods) {
  Lowered lowered(
      "struct Adder { byte _; int add_one<T>(T v) const { return (v as int) + 1; } }\n"
      "int main() { Adder a = {}; return a.add_one(4) - 5 + a.add_one(9L) - 10; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  CHECK(Lowered("struct Adder { byte _; int pick<T>(T v) const { return v as int; } }\n"
                "int main() { Adder a = {}; return a.pick(); }\n")
            .reports(muc::DiagId::SemaArgumentCount));
}

MU_TEST(hir, lowers_para_sections) {
  // Sections capture by value: reading an enclosing local is fine, writing it is not.
  Lowered lowered(
      "int main() { int a = 1; para { { int x = a + 1; } { int y = a + 2; } } "
      "return a - 1; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("para") != std::string::npos);
}

MU_TEST(hir, validates_export_functions) {
  Lowered lowered(
      "export int add(int a, int b) noexcept { return a + b; }\n"
      "int main() { return add(2, 3) - 5; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  CHECK(Lowered("export int add(int a, int b) { return a + b; }\n"
                "int main() { return 0; }\n")
            .reports(muc::DiagId::SemaUnsupported));
  CHECK(Lowered("export String f() noexcept { return \"x\"; }\n"
                "int main() { return 0; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
}

MU_TEST(hir, lowers_fstring_interpolations) {
  Lowered lowered(
      "int main() { int x = 42; bool ok = true; String name = \"mu\"; "
      "String s = f\"x={x}, ok={ok}, name={name}!\"; "
      "String braces = f\"{{{x}}}\"; "
      "return (s.length() as int) - 23 + (braces.length() as int) - 4; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_string_codepoint_at_utf8) {
  Lowered lowered(
      "int main() { String s = \"aé中\"; int r = 0; "
      "r = r + s.codepoint_at(0) - 97; "
      "r = r + s.codepoint_at(1) - 233; "
      "r = r + s.codepoint_at(2) - 20013; "
      "try { int missing = s.codepoint_at(3); r = 100; } "
      "catch (IndexException e) { r = r + 1; } "
      "return r - 1; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_string_plus) {
  Lowered lowered(
      "int main() { String a = \"ab\"; String b = \"cd\"; String c = a + b; "
      "return (c.length() as int) - 4 + (c[2] as int) - 99; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_string_concat) {
  Lowered lowered(
      "int main() { String a = \"ab\"; String b = \"cd\"; String c = a.concat(b); "
      "return (c.length() as int) - 4 + (c[0] as int) - 97 + "
      "(c[3] as int) - 100; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_string_index_with_bounds_errors) {
  Lowered lowered(
      "int main() { String s = \"abc\"; int ok = 0; "
      "try { byte b = s[1]; ok = (b as int) - 98; } "
      "catch (IndexException e) { return 1; } "
      "try { byte c = s[5]; ok = 99; } "
      "catch (IndexException e) { ok = ok + 2; } "
      "return ok - 2; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, requires_unsafe_for_unchecked_string_at) {
  CHECK(Lowered("int main() { String s = \"abc\"; return s.at(0) as int; }\n")
            .reports(muc::DiagId::SemaUnsafeRequired));
  Lowered lowered(
      "int main() { String s = \"abc\"; "
      "// SAFETY: index 0 is within the string\n"
      "unsafe { return s.at(0) as int; } }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_string_methods) {
  Lowered lowered(
      "int size_of(String s) { return s.length() as int; }\n"
      "int main() { String a = \"hello\"; String b = \"\"; "
      "int empty = if b.is_empty() { 1 } else { 0 }; "
      "int not_empty = if not a.is_empty() { 1 } else { 0 }; "
      "return size_of(a) - 5 + empty + not_empty - 2; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_export_variable_initializers) {
  Lowered lowered(
      "export int counter = 7; export double ratio = 1.5; export bool flag = true;\n"
      "int main() { // SAFETY: single-threaded access\n"
      " unsafe { int checked = if flag { 1 } else { 0 }; "
      "int ratio_ok = if ratio > 1.4 { 1 } else { 0 }; "
      "return counter - 7 + checked + ratio_ok - 2; } }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_export_variables) {
  Lowered lowered(
      "export int counter;\n"
      "int main() { // SAFETY: single-threaded access\n"
      " unsafe { counter = 5; return counter - 5; } }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, lowers_extern_variables) {
  Lowered lowered(
      "extern int _commode;\n"
      "int main() { // SAFETY: no side effects\n"
      " unsafe { int v = _commode; _commode = v; } return 0; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  CHECK(Lowered("extern int _commode;\nint main() { return _commode; }\n")
            .reports(muc::DiagId::UnsafeUnitVarAccess));
}

MU_TEST(hir, lowers_extern_calls) {
  Lowered lowered(
      "extern int abs(int x);\n"
      "int main() { // SAFETY: abs has no preconditions\n"
      " unsafe { return abs(-5) - 5; } }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  CHECK(Lowered("extern int abs(int x);\nint main() { return abs(-5); }\n")
            .reports(muc::DiagId::SemaUnsafeRequired));
  CHECK(Lowered("extern String f();\nint main() { return 0; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
}

MU_TEST(hir, lowers_string_literals) {
  Lowered lowered(
      "int main() { String a = \"hi\\nthere\"; String b = a; b = \"bye\"; return 0; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("(string \"hi") != std::string::npos);
}

MU_TEST(hir, lowers_option_result_and_question) {
  Lowered lowered(
      "Option<int> add_one(Option<int> o) { int v = o?; return Some(v + 1); }\n"
      "Result<int, int> divide(int a, int b) { if (b == 0) { return Err(1); } "
      "return Ok(a / b); }\n"
      "Result<int, int> twice(Result<int, int> r) { int v = r?; return Ok(v * 2); }\n"
      "int main() { Option<int> a = add_one(Some(4)); Option<int> b = add_one(None); "
      "Result<int, int> c = twice(divide(8, 2)); Result<int, int> d = twice(Err(3)); "
      "int r = 0; match a { Some(x): { r = r + x; } None: { r = r + 100; } } "
      "match b { Some(x): { r = r + 1000; } None: { r = r + 1; } } "
      "match c { Ok(x): { r = r + x; } Err(y): { r = r + 10000; } } "
      "match d { Ok(x): { r = r + 100000; } Err(y): { r = r + y; } } "
      "return r - 16; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("(try ") != std::string::npos);
}

MU_TEST(hir, rejects_question_outside_option_or_result) {
  CHECK(Lowered("int f(Option<int> o) { return o?; }\n")
            .reports(muc::DiagId::QuestionOutsideResultFn));
  CHECK(Lowered("Result<int, long> f(Result<int, int> r) { int v = r?; "
                "return Ok(v); }\n")
            .reports(muc::DiagId::QuestionErrorMismatch));
}

MU_TEST(hir, lowers_dynamic_is_and_as) {
  Lowered lowered(
      "interface I { int get() const; }\n"
      "const class A : I, Exception { private int v; A(int x) { v = x; } int get() const { return v; } }\n"
      "const class B : I, Exception { private int v; B(int x) { v = x; } int get() const { return v; } }\n"
      "int main() { A a = new A(5); I d = a; int r = if d is A { 1 } else { 0 }; "
      "A e = d as A; try { B bad = d as B; } catch (TypeCastException err) { r = r + 10; } "
      "return r + e.get() - 16; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("(is ") != std::string::npos);
  CHECK(lowered.dump().find("(as ") != std::string::npos);
}

MU_TEST(hir, checks_const_class_public_surface) {
  CHECK(Lowered("const class E : Exception { public int x; E() { x = 0; } }\n")
            .reports(muc::DiagId::SemaConstClassMember));
  CHECK(Lowered(
            "const class E : Exception { private int x; public: E() { x = 0; } "
            "void bump() { x += 1; } }\n")
            .reports(muc::DiagId::SemaConstClassMember));
}

MU_TEST(hir, blocks_const_class_same_type_mutation) {
  CHECK(Lowered(
            "const class E : Exception { private int x; public: E() { x = 0; } "
            "void absorb(ref E other) const { other.x = 1; } }\n")
            .reports(muc::DiagId::SemaConstClassMutation));
  CHECK(Lowered(
            "const class E : Exception { private int x; public: E() { x = 0; } "
            "static void zap(ref E other) { other.x = 0; } }\n")
            .reports(muc::DiagId::SemaConstClassMutation));
}

MU_TEST(hir, supports_is_const_predicate) {
  Lowered lowered(
      "const class E : Exception { private int x; public: E() { x = 0; } }\n"
      "bool check<T>() where T: is_const(T) { return true; }\n"
      "int main() { if not check<E>() { return 1; } return 0; }\n");
  CHECK(!lowered.diag.has_errors());
}

MU_TEST(hir, catches_errors_through_interfaces) {
  Lowered lowered(
      "interface I { int get() const; }\n"
      "const class MyError : Exception { private int v; MyError(int x) { v = x; } }\n"
      "const class Box : I, Exception { private int v; Box(int x) { v = x; } int get() const { return v; } }\n"
      "int main() { int r = 0; "
      "try { throw new MyError(1); } catch (Exception e) { r = r + 1; } "
      "try { throw new Box(7); } catch (I e) { r = r + e.get(); } "
      "try { int[1] a = [0]; int x = a[3]; } catch (Exception e) { r = r + 2; } "
      "return r - 10; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, safety_failures_raise_catchable_errors) {
  Lowered bounds(
      "int main() { int[2] a = [1, 2]; try { return a[5]; } "
      "catch (IndexException e) { return 3; } }\n");
  CHECK(!bounds.diag.has_errors());
  CHECK(!bounds.verify().has_value());

  Lowered null(
      "int main() { int* p = null; try { // SAFETY: testing the null check\n"
      " unsafe { return *p; } } catch (NullReferenceException e) { return 4; } }\n");
  CHECK(!null.diag.has_errors());
  CHECK(!null.verify().has_value());
}

MU_TEST(hir, lowers_try_throw_and_rethrow) {
  Lowered lowered(
      "const class E : Exception { private int v; E(int x) { v = x; } int get() const { return v; } }\n"
      "int g(int x) { try { if (x < 0) { throw new E(x); } return x; } "
      "catch (E e) { throw; } }\n"
      "int main() { try { g(-3); } catch (E e) { return e.get() + 3; } return 1; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(hir, validates_throwables_and_catch_order) {
  CHECK(Lowered("class Plain { int x; Plain() { x = 0; } }\n"
                "int f() { throw new Plain(); return 0; }\n")
            .reports(muc::DiagId::ThrowNotThrowable));
  CHECK(Lowered("class Plain { int x; Plain() { x = 0; } }\n"
                "int f() { try { return 1; } catch (Plain e) { return 2; } }\n")
            .reports(muc::DiagId::CatchTargetInvalid));
  CHECK(Lowered("const class E : Exception { private int x; E() { x = 0; } }\n"
                "int f() { try { return 1; } catch (E a) { return 2; } "
                "catch (E b) { return 3; } }\n")
            .reports(muc::DiagId::CatchUnreachable));
  CHECK(Lowered("const class E : Exception { private int x; E() { x = 0; } }\n"
                "int f() { try { return 1; } catch (Exception a) { return 2; } "
                "catch (E b) { return 3; } }\n")
            .reports(muc::DiagId::CatchUnreachable));
}

MU_TEST(hir, rejects_invalid_throw_and_rethrow) {
  CHECK(Lowered("int f() { throw 1; return 0; }\n").reports(muc::DiagId::SemaTypeMismatch));
  CHECK(Lowered("int f() { throw; return 0; }\n").reports(muc::DiagId::SemaUnsupported));
}

MU_TEST(hir, lowers_classes) {
  Lowered lowered(
      "class Point { int x, y; Point(int a, int b) { x = a; y = b; } "
      "int sum() const { return x + y; } void setX(int v) { x = v; } }\n"
      "int f() { Point p = new Point(3, 4); int s = p.sum(); p.x = 10; p.setX(11); "
      "return s - 7 + p.x - 11 + (sizeof(Point) as int) - 8; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("Point.sum") != std::string::npos);
}

MU_TEST(hir, lowers_class_destructors) {
  Lowered lowered(
      "class Flag { int v; Flag() { v = 0; } void bump() { v = v + 1; } }\n"
      "class C { Flag f; C(Flag p) { f = p; } ~C() { f.bump(); } }\n"
      "int helper(Flag f) { C c = new C(f); return 0; }\n"
      "int main() { Flag f = new Flag(); helper(f); return f.v - 1; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("C.__dtor") != std::string::npos);
}

MU_TEST(hir, synthesizes_class_default_constructor) {
  // A class without a user constructor gets a synthesized zero-argument constructor.
  {
    Lowered lowered("class C { int x; }\nint f() { C c = new C(); return c.x; }\n");
    CHECK(!lowered.diag.has_errors());
    CHECK(!lowered.verify().has_value());
  }
  // A const field without a default has no zero-argument constructor.
  CHECK(Lowered("class C { const int x; }\nint f() { C c = new C(); return 0; }\n")
            .reports(muc::DiagId::SynthConstField));
}

MU_TEST(hir, lowers_variant_match_with_bindings) {
  Lowered lowered(
      "variant V { A; B int; Pair int, int; }\n"
      "int f(V v) { match v { V.A: { return 10; } V.B(x): { return x + 1; } "
      "V.Pair(a, b): { return a + b; } } }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  const std::string dump = lowered.dump();
  CHECK(dump.find("#tag") != std::string::npos);
  CHECK(dump.find("#payload[1,0]") != std::string::npos);
}

MU_TEST(hir, checks_variant_match_shape) {
  CHECK(Lowered("variant V { A; B int; }\n"
                "int f(V v) { match v { V.A: { return 1; } } return 0; }\n")
            .reports(muc::DiagId::SemaNonExhaustive));
  CHECK(Lowered("variant V { A; B int; }\n"
                "int f(V v) { match v { V.A: { return 1; } V.A: { return 2; } "
                "V.B(x): { return x; } } }\n")
            .reports(muc::DiagId::SemaDuplicateName));
  CHECK(Lowered("variant V { A; B int; }\n"
                "int f(V v) { match v { V.A: { return 1; } V.B: { return 2; } } }\n")
            .reports(muc::DiagId::SemaArgumentCount));
  CHECK(Lowered("variant V { A; B int; }\n"
                "int f(V v) { match v { V.A: { return 1; } _: { return 2; } } }\n")
            .diag.has_errors() == false);
}

MU_TEST(hir, verifier_rejects_a_mutated_type) {
  Lowered lowered("int main() { return 0; }\n");
  CHECK(!lowered.verify().has_value());

  const muc::hir::HirReturn& ret = lowered.first_return();
  lowered.unit.expr(ret.value).type = lowered.types.bool_type();
  CHECK(lowered.verify().has_value());
}

MU_TEST(hir, verifier_rejects_invalid_catch_type_before_type_queries) {
  Lowered lowered("int f() { try { return 0; } catch (IndexException e) { return 1; } }\n");
  CHECK(!lowered.diag.has_errors());
  bool changed = false;
  for (std::size_t i = 0; i < lowered.unit.stmt_count(); ++i) {
    auto& statement = lowered.unit.stmt(muc::HirStmtId{static_cast<std::uint32_t>(i)});
    if (auto* attempt = std::get_if<muc::hir::HirTry>(&statement.data)) {
      attempt->catches[0].type = muc::TypeId{0xFFFFFFFFu};
      changed = true;
      break;
    }
  }
  CHECK(changed);
  if (changed) {
    const auto error = lowered.verify();
    CHECK(error.has_value());
    if (error.has_value()) CHECK(error->find("catch type is not a valid class or interface") != std::string::npos);
  }
}

MU_TEST(hir, verifier_rejects_unpaired_rethrow_bindings) {
  Lowered lowered("const class E : Exception {}\n"
                  "int f() { try { throw new E(); } catch (E e) { throw; } }\n");
  CHECK(!lowered.diag.has_errors());
  bool changed = false;
  for (std::size_t i = 0; i < lowered.unit.stmt_count(); ++i) {
    auto& statement = lowered.unit.stmt(muc::HirStmtId{static_cast<std::uint32_t>(i)});
    if (auto* thrown = std::get_if<muc::hir::HirThrow>(&statement.data);
        thrown != nullptr && thrown->rethrow) {
      thrown->tag_binding = muc::LocalId{};
      changed = true;
      break;
    }
  }
  CHECK(changed);
  if (changed) {
    const auto error = lowered.verify();
    CHECK(error.has_value());
    if (error.has_value()) CHECK(error->find("value and tag bindings") != std::string::npos);
  }
}

MU_TEST(hir, rejects_array_layout_that_overflows_the_type_size) {
  CHECK(Lowered("byte[4294967295][4294967295] huge;\nint main() { return 0; }\n")
            .reports(muc::DiagId::SemaLiteralRange));
}

MU_TEST(hir, saturates_the_enum_counter_at_int64_max) {
  // The enumerator is out of the language's int range, but the implicit next-value
  // counter must not overflow while the diagnostic is produced.
  CHECK(Lowered("enum E { A = 9223372036854775807L, B }\nint main() { return 0; }\n")
            .reports(muc::DiagId::EnumValue));
}

MU_TEST(hir, rejects_an_inclusive_range_fill_past_the_array_capacity) {
  CHECK(Lowered("int main() { long[3] xs = [1L ..= 9223372036854775807L]; return 0; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
}

MU_TEST(hir, rejects_a_negative_step_on_an_unsigned_range) {
  CHECK(Lowered("int main() { for i in 0u ..= 5u step -1 { } return 0; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
}

MU_TEST(hir, rejects_a_range_step_outside_the_bound_type) {
  CHECK(Lowered("int main() { for i in (0 as byte) .. (5 as byte) step 300 { } "
                "return 0; }\n")
            .reports(muc::DiagId::SemaTypeMismatch));
}

MU_TEST(hir, lowers_unsafe_delegate_types_and_requires_unsafe_calls) {
  Lowered ok("type F = unsafe delegate (int) => int;\n"
             "int call(F f) {\n"
             "  // SAFETY: caller supplies a valid unsafe delegate value.\n"
             "  unsafe { return f(1); }\n"
             "}\n"
             "int main() { return 0; }\n");
  CHECK(!ok.diag.has_errors());
  CHECK(!ok.verify().has_value());
  Lowered unsafe_call("type F = unsafe delegate (int) => int;\n"
                      "int call(F f) { return f(1); }\n"
                      "int main() { return 0; }\n");
  CHECK(unsafe_call.reports(muc::DiagId::SemaUnsafeRequired));
}

MU_TEST(hir, checks_generic_interface_constraints_and_binds_value_params) {
  Lowered ok("interface IMarker { int id(); }\n"
             "interface I<T> where T: IMarker { T get(); T twice() { return this.get(); } }\n"
             "interface Fixed<N: isize> { isize twice() { return N * 2; } }\n"
             "struct Good : IMarker { int id() { return 1; } }\n"
             "class C : I<Good> { Good g; C() { g = Good(); } Good get() { return g; } }\n"
             "struct Four : Fixed<4> { }\n"
             "int main() {\n"
             "  C c = new C();\n"
             "  Good a = c.twice();\n"
             "  Four f = {};\n"
             "  return a.id() + (f.twice() as int) - 3;\n"
             "}\n");
  CHECK(!ok.diag.has_errors());
  CHECK(!ok.verify().has_value());
  Lowered bad("interface IMarker { int id(); }\n"
              "interface I<T> where T: IMarker { T get(); }\n"
              "struct Bad { Bad get() { return Bad(); } }\n"
              "struct Use : I<Bad> { }\n"
              "int main() { return 0; }\n");
  CHECK(bad.reports(muc::DiagId::SemaTypeMismatch));
}

MU_TEST(hir, checks_unsafe_interface_and_extension_methods) {
  Lowered ok("interface I {\n"
             "  /// # Safety: caller must ensure the object is valid.\n"
             "  unsafe int f();\n"
             "}\n"
             "struct S : I {\n"
             "  int x;\n"
             "  /// # Safety: caller must ensure the object is valid.\n"
             "  unsafe int f() { return x; }\n"
             "}\n"
             "extend S {\n"
             "  /// # Safety: caller must provide a live receiver.\n"
             "  unsafe int g() { return this.x; }\n"
             "}\n"
             "int main() {\n"
             "  S s = {1};\n"
             "  int r = 0;\n"
             "  // SAFETY: receiver is live and the contracts hold.\n"
             "  unsafe { r = s.f() + s.g(); }\n"
             "  return r - 2;\n"
             "}\n");
  CHECK(!ok.diag.has_errors());
  CHECK(!ok.verify().has_value());
  Lowered unsafe_extend("struct S { int x; }\n"
                        "extend S {\n"
                        "  /// # Safety: caller must provide a live receiver.\n"
                        "  unsafe int g() { return this.x; }\n"
                        "}\n"
                        "int main() { S s = {1}; return s.g(); }\n");
  CHECK(unsafe_extend.reports(muc::DiagId::SemaUnsafeRequired));
  Lowered mismatched("interface I {\n"
                     "  /// # Safety: caller must ensure the object is valid.\n"
                     "  unsafe int f();\n"
                     "}\n"
                     "struct S : I { int f() { return 1; } }\n"
                     "int main() { return 0; }\n");
  CHECK(mismatched.reports(muc::DiagId::SemaTypeMismatch));
}

MU_TEST(hir, lowers_self_construction_in_interface_defaults) {
  Lowered lowered("interface I {\n"
                  "  int id();\n"
                  "  Self fresh() { return Self(); }\n"
                  "}\n"
                  "struct S : I { int x; int id() { return x; } }\n"
                  "int main() { S s = {5}; S t = s.fresh(); return t.x; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}
