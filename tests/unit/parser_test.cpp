// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      unit tests for syntax/parse and the AST shape
// not:       semantic analysis
// pass:      tests
// concept:   parsing

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#include "base/string_interner.hpp"
#include "diag/diagnostic_sink.hpp"
#include "source/source_manager.hpp"
#include "syntax/ast/ast.hpp"
#include "syntax/lex/lexer.hpp"
#include "syntax/parse/parser.hpp"
#include "test_framework.hpp"

namespace {

struct Parsed {
  muc::SourceManager sources;
  muc::DiagnosticSink diag;
  muc::StringInterner interner;
  muc::FileId file;
  muc::TokenStream tokens;
  muc::ast::Program program;

  explicit Parsed(std::string text, std::uint32_t max_nesting = 256) {
    file = sources.add_file("test.mu", std::move(text));
    tokens = muc::Lexer(sources, file, diag).tokenize();
    muc::Parser parser(tokens, sources, interner, diag, max_nesting);
    program = parser.parse_program();
  }

  [[nodiscard]] std::string_view name(muc::InternedString id) const {
    return interner.view(id);
  }

  [[nodiscard]] bool reports(muc::DiagId id) const {
    for (const muc::Diagnostic& diagnostic : diag.diagnostics()) {
      if (diagnostic.id == id) return true;
    }
    return false;
  }
};

const muc::ast::Stmt* statement_at(const muc::ast::BlockStmt* block, std::size_t index) {
  return block->stmts[index];
}

}  // namespace

MU_TEST(parser, empty_program_has_no_functions) {
  Parsed parsed("");
  CHECK(!parsed.diag.has_errors());
  CHECK(parsed.program.functions.empty());
}

MU_TEST(parser, parses_minimal_main) {
  Parsed parsed("int main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.functions.size(), 1u);

  const muc::ast::FuncDecl* main_fn = parsed.program.functions[0];
  CHECK_EQ(parsed.name(main_fn->name), std::string_view("main"));
  CHECK(main_fn->return_type != nullptr);
  CHECK(main_fn->return_type->kind == muc::ast::NodeKind::NamedType);
  const auto* return_type = static_cast<const muc::ast::NamedType*>(main_fn->return_type);
  CHECK(return_type->builtin);
  CHECK_EQ(parsed.name(return_type->name), std::string_view("int"));
  CHECK(main_fn->body != nullptr);
  CHECK_EQ(main_fn->body->stmts.size(), 1u);

  const muc::ast::Stmt* statement = statement_at(main_fn->body, 0);
  CHECK(statement->kind == muc::ast::NodeKind::Return);
  const auto* return_stmt = static_cast<const muc::ast::ReturnStmt*>(statement);
  CHECK(return_stmt->value != nullptr);
  CHECK(return_stmt->value->kind == muc::ast::NodeKind::IntLiteral);
  CHECK_EQ(static_cast<const muc::ast::IntLiteral*>(return_stmt->value)->value, 0u);
}

MU_TEST(parser, parses_params_and_binary_precedence) {
  Parsed parsed("int add(int a, int b) { return a + b * 2; }\n");
  CHECK(!parsed.diag.has_errors());
  const muc::ast::FuncDecl* function = parsed.program.functions[0];
  CHECK_EQ(function->params.size(), 2u);
  CHECK_EQ(parsed.name(function->params[0].name), std::string_view("a"));
  CHECK(function->params[0].mode == muc::ast::ParamMode::Value);

  const auto* return_stmt =
      static_cast<const muc::ast::ReturnStmt*>(statement_at(function->body, 0));
  CHECK(return_stmt->value->kind == muc::ast::NodeKind::Binary);
  const auto* add = static_cast<const muc::ast::BinaryExpr*>(return_stmt->value);
  CHECK(add->op == muc::ast::BinaryOp::Add);
  CHECK(add->rhs->kind == muc::ast::NodeKind::Binary);
  const auto* multiply = static_cast<const muc::ast::BinaryExpr*>(add->rhs);
  CHECK(multiply->op == muc::ast::BinaryOp::Multiply);
}

MU_TEST(parser, parses_if_expression_and_unary) {
  Parsed parsed("int main() { return if not flag { -1 } else { +2 }; }\n");
  CHECK(!parsed.diag.has_errors());
  const auto* return_stmt = static_cast<const muc::ast::ReturnStmt*>(
      statement_at(parsed.program.functions[0]->body, 0));
  CHECK(return_stmt->value->kind == muc::ast::NodeKind::IfExpr);

  const auto* if_expr = static_cast<const muc::ast::IfExpr*>(return_stmt->value);
  CHECK(if_expr->condition->kind == muc::ast::NodeKind::Unary);
  CHECK(if_expr->then_branch != nullptr);
  CHECK(if_expr->else_branch != nullptr);
  const auto* then_value = static_cast<const muc::ast::ExprStmt*>(
      statement_at(if_expr->then_branch, 0));
  const auto* else_value = static_cast<const muc::ast::ExprStmt*>(
      statement_at(if_expr->else_branch, 0));
  CHECK(then_value->expr->kind == muc::ast::NodeKind::Unary);
  CHECK(else_value->expr->kind == muc::ast::NodeKind::Unary);
}

MU_TEST(parser, parses_postfix_chains) {
  Parsed parsed("int main() { return f(a).b[0]; }\n");
  CHECK(!parsed.diag.has_errors());
  const auto* return_stmt = static_cast<const muc::ast::ReturnStmt*>(
      statement_at(parsed.program.functions[0]->body, 0));

  CHECK(return_stmt->value->kind == muc::ast::NodeKind::Index);
  const auto* index = static_cast<const muc::ast::IndexExpr*>(return_stmt->value);
  CHECK(index->base->kind == muc::ast::NodeKind::Field);
  const auto* field = static_cast<const muc::ast::FieldExpr*>(index->base);
  CHECK_EQ(parsed.name(field->field), std::string_view("b"));
  CHECK(field->base->kind == muc::ast::NodeKind::Call);
  const auto* call = static_cast<const muc::ast::CallExpr*>(field->base);
  CHECK_EQ(call->args.size(), 1u);
}

MU_TEST(parser, parses_local_declarations) {
  Parsed parsed("int main() { int x = 1; auto y = x; return y; }\n");
  CHECK(!parsed.diag.has_errors());
  const muc::ast::BlockStmt* body = parsed.program.functions[0]->body;
  CHECK_EQ(body->stmts.size(), 3u);

  CHECK(body->stmts[0]->kind == muc::ast::NodeKind::DeclStmt);
  const auto* x = static_cast<const muc::ast::DeclStmt*>(body->stmts[0]);
  CHECK_EQ(parsed.name(x->name), std::string_view("x"));
  CHECK(!x->is_auto);
  CHECK(x->type != nullptr);
  CHECK(x->init != nullptr);

  const auto* y = static_cast<const muc::ast::DeclStmt*>(body->stmts[1]);
  CHECK(y->is_auto);
  CHECK(y->type == nullptr);

  const auto* ret = static_cast<const muc::ast::ReturnStmt*>(body->stmts[2]);
  CHECK(ret->value->kind == muc::ast::NodeKind::Identifier);
}

MU_TEST(parser, parses_pointer_and_array_types) {
  Parsed parsed("int main() { int* p = null; int[4] a; return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  const muc::ast::BlockStmt* body = parsed.program.functions[0]->body;
  const auto* pointer = static_cast<const muc::ast::DeclStmt*>(body->stmts[0]);
  CHECK(pointer->type->kind == muc::ast::NodeKind::PointerType);

  const auto* array = static_cast<const muc::ast::DeclStmt*>(body->stmts[1]);
  CHECK(array->type->kind == muc::ast::NodeKind::ArrayType);
}

MU_TEST(parser, parses_param_modes_and_ref_return) {
  Parsed parsed("const ref int get(const ref int value) { return value; }\n");
  CHECK(!parsed.diag.has_errors());
  const muc::ast::FuncDecl* function = parsed.program.functions[0];
  CHECK(function->returns_ref);
  CHECK_EQ(function->params.size(), 1u);
  CHECK(function->params[0].mode == muc::ast::ParamMode::ConstRef);
}

MU_TEST(parser, rejects_function_declarations_without_a_body) {
  Parsed parsed("void f();\n");
  CHECK(parsed.reports(muc::DiagId::SemaUnsupported));
  CHECK_EQ(parsed.program.functions.size(), 1u);
  CHECK(parsed.program.functions[0]->body == nullptr);
}

MU_TEST(parser, reports_missing_semicolon) {
  Parsed parsed("int main() { int a = 1 return a; }\n");
  CHECK(parsed.reports(muc::DiagId::ParseExpectedToken));
}

MU_TEST(parser, allows_missing_final_semicolon_before_brace) {
  Parsed parsed("int main() { int a = 1; { a = 2 } return a - 2 }\n");
  CHECK(!parsed.diag.has_errors());
}

MU_TEST(parser, parses_extend_declarations) {
  Parsed parsed("extend Point with I;\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.extends.size(), 1u);
}


MU_TEST(parser, parses_dynamic_interface_types) {
  Parsed parsed(
      "interface Shape { int area() const; }\n"
      "class R : Shape { int area() const { return 1; } }\n"
      "int apply(dynamic Shape s) { return s.area(); }\n"
      "int main() { R r = new R(); return apply(r); }\n");
  CHECK(!parsed.diag.has_errors());
}

MU_TEST(parser, parses_interface_declarations) {
  Parsed parsed(
      "interface Shape { int area() const; void scale(int f); }\n"
      "class Rect : Shape { int w, h; int area() const { return w * h; } "
      "void scale(int f) { w = w * f; } }\n"
      "int main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.interfaces.size(), 1u);
  CHECK_EQ(parsed.program.interfaces[0]->methods.size(), 2u);
  CHECK(parsed.program.interfaces[0]->methods[0].is_const);
  CHECK_EQ(parsed.program.structs[0]->interfaces.size(), 1u);

  Parsed inherited("interface J : I { int f(); }\nint main() { return 0; }\n");
  CHECK(!inherited.diag.has_errors());
  CHECK_EQ(inherited.program.interfaces[0]->supers.size(), 1u);
}

MU_TEST(parser, reports_unsupported_statements) {
  Parsed parsed("int main() { extend X; return 0; }\n");
  CHECK(parsed.reports(muc::DiagId::ParseUnexpectedToken));
}

MU_TEST(parser, parses_for_break_continue) {
  Parsed parsed(
      "int f(int n) { int s = 0; for (int i = 0; i < n; i = i + 1) { if (i > 2) { break; } "
      "if (i == 1) { continue; } s = s + i; } return s; }\n");
  CHECK(!parsed.diag.has_errors());
  const muc::ast::BlockStmt* body = parsed.program.functions[0]->body;
  CHECK(body->stmts[1]->kind == muc::ast::NodeKind::ForStmt);
  const auto* loop = static_cast<const muc::ast::ForStmt*>(body->stmts[1]);
  CHECK(loop->init != nullptr);
  CHECK(loop->condition != nullptr);
  CHECK(loop->step != nullptr);
  CHECK_EQ(loop->body->stmts.size(), 3u);
  const auto* first_if = static_cast<const muc::ast::IfStmt*>(loop->body->stmts[0]);
  CHECK_EQ(first_if->then_branch->stmts[0]->kind, muc::ast::NodeKind::BreakStmt);
  const auto* second_if = static_cast<const muc::ast::IfStmt*>(loop->body->stmts[1]);
  CHECK_EQ(second_if->then_branch->stmts[0]->kind, muc::ast::NodeKind::ContinueStmt);
}

MU_TEST(parser, parses_an_empty_for_header) {
  Parsed parsed("int f() { int i = 0; for (;;) { if (i > 2) { break; } i = i + 1; } return i; }\n");
  CHECK(!parsed.diag.has_errors());
  const auto* loop = static_cast<const muc::ast::ForStmt*>(
      parsed.program.functions[0]->body->stmts[1]);
  CHECK(loop->init == nullptr);
  CHECK(loop->condition == nullptr);
  CHECK(loop->step == nullptr);
}

MU_TEST(parser, parses_if_else_chain) {
  Parsed parsed("int f(bool c) { if (c) { return 1; } else if (c) { return 2; } else { return 3; } }\n");
  CHECK(!parsed.diag.has_errors());
  const muc::ast::BlockStmt* body = parsed.program.functions[0]->body;
  CHECK_EQ(body->stmts.size(), 1u);
  CHECK(body->stmts[0]->kind == muc::ast::NodeKind::IfStmt);
  const auto* first = static_cast<const muc::ast::IfStmt*>(body->stmts[0]);
  CHECK(first->then_branch != nullptr);
  CHECK(first->else_branch != nullptr);
  CHECK(first->else_branch->kind == muc::ast::NodeKind::IfStmt);
}

MU_TEST(parser, parses_while_and_assignment) {
  Parsed parsed("int f() { int x = 0; while (x < 3) { x = x + 1; } return x; }\n");
  CHECK(!parsed.diag.has_errors());
  const muc::ast::BlockStmt* body = parsed.program.functions[0]->body;
  CHECK_EQ(body->stmts.size(), 3u);
  CHECK(body->stmts[1]->kind == muc::ast::NodeKind::WhileStmt);
  const auto* loop = static_cast<const muc::ast::WhileStmt*>(body->stmts[1]);
  CHECK_EQ(loop->body->stmts.size(), 1u);
  CHECK(loop->body->stmts[0]->kind == muc::ast::NodeKind::AssignStmt);
  const auto* assign = static_cast<const muc::ast::AssignStmt*>(loop->body->stmts[0]);
  CHECK(assign->op == muc::ast::AssignOp::Assign);
}

MU_TEST(parser, parses_array_literals_and_indexing) {
  Parsed parsed("int f() { int[3] a = [1, 2, 3]; return a[0]; }\n");
  CHECK(!parsed.diag.has_errors());
  const muc::ast::BlockStmt* body = parsed.program.functions[0]->body;
  const auto* decl = static_cast<const muc::ast::DeclStmt*>(body->stmts[0]);
  CHECK(decl->init != nullptr);
  CHECK(decl->init->kind == muc::ast::NodeKind::ArrayLiteral);
  const auto* literal = static_cast<const muc::ast::ArrayLiteralExpr*>(decl->init);
  CHECK_EQ(literal->elements.size(), 3u);

  const auto* ret = static_cast<const muc::ast::ReturnStmt*>(body->stmts[1]);
  CHECK(ret->value->kind == muc::ast::NodeKind::Index);
}

MU_TEST(parser, parses_for_in_statements) {
  Parsed parsed(
      "int f() { int[3] a = [1, 2, 3]; int s = 0; for i, v in a step 2 { s = s + v; } "
      "return s; }\n");
  CHECK(!parsed.diag.has_errors());
  const auto* loop = static_cast<const muc::ast::ForInStmt*>(
      parsed.program.functions[0]->body->stmts[2]);
  CHECK(loop->kind == muc::ast::NodeKind::ForInStmt);
  CHECK(loop->index_name.valid());
  CHECK_EQ(parsed.name(loop->value_name), std::string_view("v"));
  CHECK(loop->step != nullptr);

  Parsed by_ref(
      "int f() { int[3] a = [1, 2, 3]; for ref v in a { } "
      "for const ref w in a { } return 0; }\n");
  CHECK(!by_ref.diag.has_errors());
  const auto* ref_loop = static_cast<const muc::ast::ForInStmt*>(
      by_ref.program.functions[0]->body->stmts[1]);
  CHECK(ref_loop->by_reference);
  CHECK(!ref_loop->is_const_ref);
  const auto* const_ref_loop = static_cast<const muc::ast::ForInStmt*>(
      by_ref.program.functions[0]->body->stmts[2]);
  CHECK(const_ref_loop->by_reference);
  CHECK(const_ref_loop->is_const_ref);
}

MU_TEST(parser, parses_match_statements) {
  Parsed parsed(
      "enum C { A, B }\nint f(C c) { match c { C.A: { return 1; } _: { return 2; } } }\n");
  CHECK(!parsed.diag.has_errors());
  const auto* match_stmt = static_cast<const muc::ast::MatchStmt*>(
      parsed.program.functions[0]->body->stmts[0]);
  CHECK(match_stmt->kind == muc::ast::NodeKind::MatchStmt);
  CHECK_EQ(match_stmt->arms.size(), 2u);
  CHECK(match_stmt->arms[0].pattern != nullptr);
  CHECK(match_stmt->arms[1].pattern == nullptr);
}

MU_TEST(parser, parses_struct_methods) {
  Parsed parsed(
      "struct P { int x; int get() const { return x; } void set(int v) { x = v; } }\n");
  CHECK(!parsed.diag.has_errors());
  const muc::ast::StructDecl* decl = parsed.program.structs[0];
  CHECK_EQ(decl->methods.size(), 2u);
  CHECK_EQ(parsed.name(decl->methods[0]->name), std::string_view("get"));
  CHECK_EQ(parsed.name(decl->methods[1]->name), std::string_view("set"));
  CHECK_EQ(decl->methods[1]->params.size(), 1u);

  Parsed ctor("struct P { int x; P(int v) { x = v; } }\n");
  CHECK(!ctor.diag.has_errors());
  CHECK_EQ(ctor.program.structs[0]->methods.size(), 1u);
  CHECK(ctor.program.structs[0]->methods[0]->is_constructor);
}

MU_TEST(parser, distinguishes_pointer_declarations_from_multiplication) {
  Parsed parsed(
      "struct P { int x; }\n"
      "int f() { P* q = null; int a = 2; int b = 3; a * b; return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  const muc::ast::BlockStmt* body = parsed.program.functions[0]->body;
  CHECK(body->stmts[0]->kind == muc::ast::NodeKind::DeclStmt);
  const auto* q = static_cast<const muc::ast::DeclStmt*>(body->stmts[0]);
  CHECK(q->type->kind == muc::ast::NodeKind::PointerType);
  CHECK_EQ(parsed.name(q->name), std::string_view("q"));
  CHECK(body->stmts[3]->kind == muc::ast::NodeKind::ExprStmt);
  CHECK_EQ(static_cast<const muc::ast::ExprStmt*>(body->stmts[3])->expr->kind,
           muc::ast::NodeKind::Binary);
}

MU_TEST(parser, parses_member_visibility_sections) {
  Parsed parsed(
      "struct C { private: int v; int secret() const { return v; } "
      "public: int get() const { return v; } }\n");
  CHECK(!parsed.diag.has_errors());
  const muc::ast::StructDecl* decl = parsed.program.structs[0];
  CHECK(decl->fields[0].is_private);
  CHECK(decl->methods[0]->is_private);
  CHECK(!decl->methods[1]->is_private);
}

MU_TEST(parser, parses_class_declarations) {
  Parsed parsed(
      "class Point { int x, y; Point(int a, int b) { x = a; y = b; } "
      "int sum() const { return x + y; } }\n"
      "int main() { Point p = new Point(1, 2); return p.sum(); }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.structs.size(), 1u);
  CHECK(parsed.program.structs[0]->is_class);
  CHECK_EQ(parsed.program.structs[0]->methods.size(), 2u);
}

MU_TEST(parser, parses_destructors) {
  Parsed parsed(
      "class C { int x; C() { x = 0; } ~C() { x = 1; } }\n"
      "int main() { C c = new C(); return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.structs[0]->methods.size(), 2u);
  bool saw_destructor = false;
  for (const muc::ast::FuncDecl* method : parsed.program.structs[0]->methods) {
    if (method->is_destructor) saw_destructor = true;
  }
  CHECK(saw_destructor);
}

MU_TEST(parser, parses_lifecycle_hooks) {
  Parsed parsed(
      "struct S { int x; ~S() {} S(const ref S other) { x = other.x; } "
      "void operator=(const ref S other) { x = other.x; } "
      "S(move S other) { x = other.x; } void operator=(move S other) { x = other.x; } }\n"
      "int main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  bool copy_ctor = false;
  bool move_ctor = false;
  bool copy_assign = false;
  bool move_assign = false;
  for (const muc::ast::FuncDecl* method : parsed.program.structs[0]->methods) {
    copy_ctor = copy_ctor || method->is_copy_constructor;
    move_ctor = move_ctor || method->is_move_constructor;
    copy_assign = copy_assign || method->is_copy_assignment;
    move_assign = move_assign || method->is_move_assignment;
  }
  CHECK(copy_ctor);
  CHECK(move_ctor);
  CHECK(copy_assign);
  CHECK(move_assign);
}

MU_TEST(parser, parses_weak_capture) {
  Parsed parsed(
      "class C { int v; C(int x) { v = x; } }\n"
      "int main() { C c = new C(1); auto f = lambda [weak c](int x) => x; return 0; }\n");
  CHECK(!parsed.diag.has_errors());
}

MU_TEST(parser, parses_static_and_member_operators) {
  Parsed parsed(
      "struct S { int v; "
      "static S operator+(const ref S left, const ref S right) { return S(left.v + right.v); } "
      "static bool operator==(const ref S left, const ref S right) { return left.v == right.v; } "
      "void operator+=(const ref S other) { v = v + other.v; } "
      "S operator-() const { return S(-v); } }\n"
      "int main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  std::size_t operators = 0;
  for (const muc::ast::FuncDecl* method : parsed.program.structs[0]->methods) {
    if (method->is_operator) ++operators;
  }
  CHECK_EQ(operators, 4u);
}

MU_TEST(parser, parses_interface_operators) {
  Parsed parsed(
      "interface IAdd { static Self operator+(Self left, Self right); }\n"
      "int main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.interfaces.size(), 1u);
  CHECK_EQ(parsed.program.interfaces[0]->methods.size(), 1u);
  CHECK(parsed.program.interfaces[0]->methods[0].is_operator);
  CHECK(parsed.program.interfaces[0]->methods[0].is_static);
}

MU_TEST(parser, parses_increment_and_compound_assignment) {
  Parsed parsed(
      "int f() { int i = 0; i++; ++i; i += 2; i -= 1; i *= 3; i /= 2; i %= 5; "
      "i <<= 1; i >>= 1; i &= 7; i |= 8; i ^= 15; return i; }\n");
  CHECK(!parsed.diag.has_errors());

  Parsed pointer(
      "int f() { int x = 0; int* p = &x; // SAFETY: p is live\n"
      " unsafe { p++; ++p; p += 1; p -= 1; } return x; }\n");
  CHECK(!pointer.diag.has_errors());
}

MU_TEST(parser, parses_interface_default_methods) {
  Parsed parsed(
      "interface Base { int get() const; int twice() const { return get() * 2; } }\n"
      "int main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK(parsed.program.interfaces[0]->methods[1].body != nullptr);
  CHECK(parsed.program.interfaces[0]->methods[0].body == nullptr);
}

MU_TEST(parser, parses_generic_functions) {
  Parsed parsed(
      "T max<T>(T a, T b) { return if a > b { a } else { b }; }\n"
      "int main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.functions[0]->type_params.size(), 1u);
}

MU_TEST(parser, parses_generic_struct_declarations) {
  Parsed parsed(
      "struct Box<T> { T value; }\n"
      "struct Pair<A, B> { A first; B second; }\n"
      "int main() { Box<int> b = {1}; return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.structs[0]->type_params.size(), 1u);
  CHECK_EQ(parsed.program.structs[1]->type_params.size(), 2u);
}

MU_TEST(parser, parses_noexcept_functions) {
  Parsed parsed(
      "int f() noexcept { return 0; }\n"
      "struct S { byte _; int g() noexcept { return 1; } };\n"
      "int main() { return f(); }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK(parsed.program.functions[0]->is_noexcept);
  CHECK(parsed.program.structs[0]->methods[0]->is_noexcept);
}

MU_TEST(parser, parses_delegate_types) {
  Parsed parsed(
      "int apply(delegate (int) => int f, int x) { return f(x); }\n"
      "int main() { delegate (int) => int d = apply; return 0; }\n");
  CHECK(!parsed.diag.has_errors());
}

MU_TEST(parser, parses_fstring_format_specifiers) {
  Parsed parsed("int main() { int x = 255; String s = f\"{x:x} {x:X} {x:o}\"; "
                "return 0; }\n");
  CHECK(!parsed.diag.has_errors());
}

MU_TEST(parser, parses_new_expressions) {
  Parsed parsed(
      "class P { int x; P(int a) { this.x = a; } }\n"
      "int main() { P p = new P(3); P q = new P(x = 4); return p.x; }\n");
  CHECK(!parsed.diag.has_errors());
}

MU_TEST(parser, parses_block_lambdas) {
  Parsed parsed(
      "int main() { auto twice = lambda (int x) => { int y = x * 2; return y; }; "
      "return twice(1); }\n");
  CHECK(!parsed.diag.has_errors());
}

MU_TEST(parser, parses_non_capturing_lambdas) {
  Parsed parsed(
      "int main() { auto inc = lambda (int x) => x + 1; "
      "auto f = apply(lambda (int y) => y * 2); return inc(1); }\n");
  CHECK(!parsed.diag.has_errors());
}

MU_TEST(parser, parses_para_for) {
  Parsed parsed(
      "int main() { int[3] a = [1, 2, 3]; "
      "para for x in a { int y = x; } return 0; }\n");
  CHECK(!parsed.diag.has_errors());
}

MU_TEST(parser, parses_para_expressions) {
  Parsed parsed(
      "int main() { int[3] r = para { {1} {2} {3} }; return r[0]; }\n");
  CHECK(!parsed.diag.has_errors());
}

MU_TEST(parser, parses_fstring_interpolations) {
  Parsed parsed(
      "int main() { int x = 1; String s = f\"x={x}, y={x + 1}!\"; "
      "String b = f\"{{literal}}\"; return 0; }\n");
  CHECK(!parsed.diag.has_errors());
}

MU_TEST(parser, parses_function_pointer_types) {
  Parsed parsed(
      "int add(int a, int b) { return a + b; }\n"
      "int apply((int, int) => int f, int x, int y) { return f(x, y); }\n"
      "int main() { return apply(add, 4, 5); }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.functions[1]->params.size(), 3u);
}

MU_TEST(parser, parses_generic_constraints) {
  Parsed parsed(
      "interface I { int f() const; }\n"
      "T id<T>(T v) where T: I { return v; }\n"
      "struct Box<T> where T: I { T value; }\n"
      "int main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.functions[0]->type_constraints.size(), 1u);
  CHECK(parsed.program.functions[0]->type_constraints[0] != nullptr);
  CHECK_EQ(parsed.program.structs[0]->type_constraints.size(), 1u);
}

MU_TEST(parser, parses_generic_methods) {
  Parsed parsed(
      "struct Adder { byte _; int add_one<T>(T v) const { return (v as int) + 1; } }\n"
      "int main() { Adder a = {}; return a.add_one(4); }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.structs[0]->methods[0]->type_params.size(), 1u);
}

MU_TEST(parser, parses_para_statements) {
  Parsed parsed(
      "int main() { int a = 0; para { { a = 1; } { a = 2; } } return a; }\n");
  CHECK(!parsed.diag.has_errors());
  const auto* para = static_cast<const muc::ast::ParaStmt*>(
      parsed.program.functions[0]->body->stmts[1]);
  CHECK_EQ(para->sections.size(), 2u);
}

MU_TEST(parser, parses_export_variables) {
  Parsed parsed("export int counter;\nint main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.export_vars.size(), 1u);
  CHECK_EQ(parsed.name(parsed.program.export_vars[0]->name),
           std::string_view("counter"));
}

MU_TEST(parser, parses_export_functions) {
  Parsed parsed("export int add(int a, int b) noexcept { return a + b; }\nint main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK(parsed.program.functions[0]->is_export);
  CHECK(parsed.program.functions[0]->is_noexcept);
}

MU_TEST(parser, parses_variadic_extern_functions) {
  Parsed parsed("extern int _snprintf(byte* b, isize n, byte* f, ...);\n"
                "int main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK(parsed.program.functions[0]->is_variadic);
  CHECK_EQ(parsed.program.functions[0]->params.size(), 3u);
}

MU_TEST(parser, parses_extern_variables) {
  Parsed parsed("extern int _commode;\nint main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.extern_vars.size(), 1u);
  CHECK_EQ(parsed.name(parsed.program.extern_vars[0]->name),
           std::string_view("_commode"));
}

MU_TEST(parser, parses_extern_declarations) {
  Parsed parsed("extern int abs(int x);\nint main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.functions.size(), 2u);
  CHECK(parsed.program.functions[0]->is_extern);
  CHECK(parsed.program.functions[0]->body == nullptr);
}

MU_TEST(parser, parses_try_and_throw) {
  Parsed parsed(
      "const class E : Exception { private int v; E() { v = 0; } }\n"
      "int f() { try { throw new E(); } catch (E e) { throw; } return 0; }\n"
      "int main() { try { return f(); } catch (E e) { return 1; } }\n");
  CHECK(!parsed.diag.has_errors());

  bool saw_try = false;
  bool saw_throw = false;
  for (const muc::ast::Stmt* statement : parsed.program.functions[0]->body->stmts) {
    if (statement->kind == muc::ast::NodeKind::TryStmt) saw_try = true;
  }
  CHECK(saw_try);
  (void)saw_throw;
}

MU_TEST(parser, parses_block_if_expressions) {
  Parsed parsed("int f(bool c) { int a = if c { 1 } else { 0 }; return a; }\n");
  CHECK(!parsed.diag.has_errors());

  Parsed nested(
      "int f(bool a, bool b) { return if a { 1 } else if b { 2 } else { 3 }; }\n");
  CHECK(!nested.diag.has_errors());
  const auto* return_stmt = static_cast<const muc::ast::ReturnStmt*>(
      statement_at(nested.program.functions[0]->body, 0));
  CHECK(return_stmt->value->kind == muc::ast::NodeKind::IfExpr);
  CHECK(static_cast<const muc::ast::IfExpr*>(return_stmt->value)->else_if != nullptr);

  Parsed multi("int f(bool c) { int x = 0; return if c { x = 2; x + 1; } else { 0; }; }\n");
  CHECK(!multi.diag.has_errors());

  Parsed parenthesized("int f(bool a) { return (if a { 1 } else { 2 }); }\n");
  CHECK(parenthesized.reports(muc::DiagId::IfExprContext));

  Parsed argument("int g(int x) { return x; } int f(bool a) { return g(if a { 1 } else { 2 }); }\n");
  CHECK(argument.reports(muc::DiagId::IfExprContext));

  Parsed old("int f(bool c) { return c ? 1 : 2; }\n");
  CHECK(old.diag.has_errors());
  Parsed python_style("int f(bool c) { return 1 if c else 2; }\n");
  CHECK(python_style.diag.has_errors());
}

MU_TEST(parser, parses_variant_declarations) {
  Parsed parsed(
      "variant V { A; B int; Pair int, int; }\nint main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.variants.size(), 1u);
  const muc::ast::VariantDecl* decl = parsed.program.variants[0];
  CHECK_EQ(decl->alternatives.size(), 3u);
  CHECK_EQ(decl->alternatives[0].payload.size(), 0u);
  CHECK_EQ(decl->alternatives[1].payload.size(), 1u);
  CHECK_EQ(decl->alternatives[2].payload.size(), 2u);

  Parsed single("variant V { Only int; }\nint main() { return 0; }\n");
  CHECK(single.reports(muc::DiagId::SemaTypeMismatch));
}

MU_TEST(parser, parses_layout_modifiers) {
  Parsed parsed(
      "packed struct P { byte a; int b; }\n"
      "align(16) struct A { int x; }\n"
      "packed align(8) union U { int i; }\n"
      "int main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK(parsed.program.structs[0]->layout.packed);
  CHECK_EQ(parsed.program.structs[0]->layout.align, 0u);
  CHECK_EQ(parsed.program.structs[1]->layout.align, 16u);
  CHECK(parsed.program.unions[0]->layout.packed);
  CHECK_EQ(parsed.program.unions[0]->layout.align, 8u);

  Parsed bad("align(4) enum E { A }\nint main() { return 0; }\n");
  CHECK(bad.reports(muc::DiagId::LayoutTarget));
}

MU_TEST(parser, parses_union_declarations) {
  Parsed parsed("union U { int i; float f; }\nint main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.unions.size(), 1u);
  const muc::ast::UnionDecl* decl = parsed.program.unions[0];
  CHECK_EQ(parsed.name(decl->name), std::string_view("U"));
  CHECK_EQ(decl->fields.size(), 2u);

  Parsed methods("union U { int f(); }\nint main() { return 0; }\n");
  CHECK(methods.reports(muc::DiagId::SemaUnsupported));

  Parsed generic("union Slot<T> { T value; }\nint main() { return 0; }\n");
  CHECK(!generic.diag.has_errors());
  CHECK_EQ(generic.program.unions.size(), 1u);
  CHECK_EQ(generic.program.unions[0]->type_params.size(), 1u);
  CHECK_EQ(generic.program.unions[0]->value_params.size(), 1u);

  Parsed empty("union U { }\nint main() { return 0; }\n");
  CHECK(empty.reports(muc::DiagId::SemaTypeMismatch));

  Parsed private_section("union U { private: int i; }\nint main() { return 0; }\n");
  CHECK(private_section.reports(muc::DiagId::SemaUnsupported));

  Parsed nocopy("nocopy union U { int i; }\nint main() { return 0; }\n");
  CHECK(nocopy.reports(muc::DiagId::SemaUnsupported));

  Parsed inherit("union U : I { int i; }\nint main() { return 0; }\n");
  CHECK(inherit.reports(muc::DiagId::SemaUnsupported));
}

MU_TEST(parser, parses_anonymous_unions) {
  Parsed parsed(
      "struct S { union { int i; float f; }; int tag; }\n"
      "int main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.structs[0]->fields.size(), 2u);
  const muc::ast::FieldDecl& anon = parsed.program.structs[0]->fields[0];
  CHECK(anon.is_anonymous_union);
  CHECK_EQ(anon.anonymous_members.size(), 2u);
  CHECK(!parsed.program.structs[0]->fields[1].is_anonymous_union);

  Parsed nested(
      "union U { union { int i; }; long w; }\nint main() { return 0; }\n");
  CHECK(!nested.diag.has_errors());
  CHECK(nested.program.unions[0]->fields[0].is_anonymous_union);

  Parsed in_class(
      "class C { union { int i; float f; }; }\nint main() { return 0; }\n");
  CHECK(in_class.reports(muc::DiagId::SemaUnsupported));

  Parsed named_nested(
      "struct S { union Inner { int i; }; }\nint main() { return 0; }\n");
  CHECK(named_nested.reports(muc::DiagId::SemaUnsupported));
}

MU_TEST(parser, accepts_empty_structs) {
  Parsed empty("struct S { }\nint main() { return 0; }\n");
  CHECK(!empty.diag.has_errors());

  // An empty class is a handle value and stays allowed.
  Parsed cls("class C { }\nint main() { return 0; }\n");
  CHECK(!cls.diag.has_errors());
}

MU_TEST(parser, parses_enum_declarations) {
  Parsed parsed("enum Color { Red, Green = 3, Blue }\nint main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.enums.size(), 1u);
  const muc::ast::EnumDecl* decl = parsed.program.enums[0];
  CHECK_EQ(parsed.name(decl->name), std::string_view("Color"));
  CHECK_EQ(decl->variants.size(), 3u);
  CHECK(!decl->variants[0].has_value);
  CHECK(decl->variants[1].has_value);
  CHECK_EQ(decl->variants[1].value, 3);
  CHECK(decl->underlying == nullptr);
}

MU_TEST(parser, parses_enum_underlying_type) {
  Parsed parsed("enum Color : byte { Red, Green = 200 }\nint main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.enums.size(), 1u);
  const muc::ast::EnumDecl* decl = parsed.program.enums[0];
  CHECK(decl->underlying != nullptr);
  CHECK(decl->underlying->kind == muc::ast::NodeKind::NamedType);
  const auto* named = static_cast<const muc::ast::NamedType*>(decl->underlying);
  CHECK_EQ(parsed.name(named->name), std::string_view("byte"));
  CHECK(named->builtin);
  CHECK_EQ(decl->variants.size(), 2u);
  CHECK_EQ(decl->variants[1].value, 200);
}

MU_TEST(parser, parses_struct_declarations) {
  Parsed parsed("struct Point { int x, y; byte z; }\nint main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.structs.size(), 1u);
  const muc::ast::StructDecl* decl = parsed.program.structs[0];
  CHECK_EQ(parsed.name(decl->name), std::string_view("Point"));
  CHECK_EQ(decl->fields.size(), 3u);
  CHECK_EQ(parsed.name(decl->fields[0].name), std::string_view("x"));
  CHECK_EQ(parsed.name(decl->fields[2].name), std::string_view("z"));
}

MU_TEST(parser, parses_unsafe_blocks_and_safety_comments) {
  Parsed with_safety(
      "int f() { int x = 1; // SAFETY: x is alive\n unsafe { return x; } }\n");
  CHECK(!with_safety.diag.has_errors());
  const auto* with = static_cast<const muc::ast::UnsafeStmt*>(
      with_safety.program.functions[0]->body->stmts[1]);
  CHECK(with->kind == muc::ast::NodeKind::UnsafeStmt);
  CHECK(with->has_safety_comment);

  Parsed without_safety("int f() { unsafe { return 0; } }\n");
  CHECK(!without_safety.diag.has_errors());
  const auto* without = static_cast<const muc::ast::UnsafeStmt*>(
      without_safety.program.functions[0]->body->stmts[0]);
  CHECK(!without->has_safety_comment);
}

MU_TEST(parser, parses_sizeof_and_alignof_types) {
  Parsed parsed("isize f() { return sizeof(int) + alignof(long); }\n");
  CHECK(!parsed.diag.has_errors());
  const auto* ret = static_cast<const muc::ast::ReturnStmt*>(
      parsed.program.functions[0]->body->stmts[0]);
  CHECK(ret->value->kind == muc::ast::NodeKind::Binary);
  const auto* add = static_cast<const muc::ast::BinaryExpr*>(ret->value);
  CHECK(add->lhs->kind == muc::ast::NodeKind::SizeofType);
  CHECK(add->rhs->kind == muc::ast::NodeKind::SizeofType);
  CHECK(!static_cast<const muc::ast::SizeofTypeExpr*>(add->lhs)->is_alignof);
  CHECK(static_cast<const muc::ast::SizeofTypeExpr*>(add->rhs)->is_alignof);
}

MU_TEST(parser, parses_qualified_generic_sizeof_operand) {
  // `sizeof(unit.Type<T>)` is a type operand; a dotted name followed by a comparison is
  // still an expression operand.
  Parsed parsed(
      "isize f() { return sizeof(genx.slot.Box<int>) + sizeof(a.b < c > (d)); }\n");
  CHECK(!parsed.diag.has_errors());
  const auto* ret = static_cast<const muc::ast::ReturnStmt*>(
      parsed.program.functions[0]->body->stmts[0]);
  const auto* add = static_cast<const muc::ast::BinaryExpr*>(ret->value);
  CHECK(add->lhs->kind == muc::ast::NodeKind::SizeofType);
  const auto* type = static_cast<const muc::ast::SizeofTypeExpr*>(add->lhs);
  CHECK(type->type->kind == muc::ast::NodeKind::GenericType);
  const auto* generic = static_cast<const muc::ast::GenericType*>(type->type);
  CHECK(parsed.name(generic->name) == "genx.slot.Box");
  CHECK(generic->args.size() == 1);
  CHECK(add->rhs->kind == muc::ast::NodeKind::SizeofExpr);
}

MU_TEST(parser, parses_compound_assignment) {
  Parsed parsed("int f() { int x = 0; x += 2; x <<= 1; return x; }\n");
  CHECK(!parsed.diag.has_errors());
  const muc::ast::BlockStmt* body = parsed.program.functions[0]->body;
  CHECK(static_cast<const muc::ast::AssignStmt*>(body->stmts[1])->op ==
        muc::ast::AssignOp::Add);
  CHECK(static_cast<const muc::ast::AssignStmt*>(body->stmts[2])->op ==
        muc::ast::AssignOp::ShiftLeft);
}

MU_TEST(parser, parses_generic_variant_declaration) {
  Parsed parsed("variant Maybe<T> { Some T; None; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK(parsed.program.variants.size() == 1);
  if (parsed.program.variants.size() == 1) {
    const muc::ast::VariantDecl* variant = parsed.program.variants.front();
    CHECK(variant->type_params.size() == 1);
    if (!variant->type_params.empty()) {
      CHECK(parsed.name(variant->type_params[0]) == "T");
    }
    CHECK(variant->alternatives.size() == 2);
  }
}

MU_TEST(parser, rejects_excessive_expression_nesting) {
  std::string text = "int main() { return ";
  text.append(300, '(');
  text += "1";
  text.append(300, ')');
  text += "; }\n";
  Parsed parsed(std::move(text));
  CHECK(parsed.reports(muc::DiagId::ParseNestingTooDeep));
}

MU_TEST(parser, accepts_expression_nesting_within_limit) {
  std::string text = "int main() { return ";
  text.append(200, '(');
  text += "1";
  text.append(200, ')');
  text += "; }\n";
  Parsed parsed(std::move(text));
  CHECK(!parsed.diag.has_errors());
}

MU_TEST(parser, honors_a_custom_nesting_limit) {
  std::string text = "int main() { return ";
  text.append(40, '(');
  text += "1";
  text.append(40, ')');
  text += "; }\n";
  Parsed parsed(std::move(text), 32);
  CHECK(parsed.reports(muc::DiagId::ParseNestingTooDeep));
}

MU_TEST(parser, rejects_excessive_postfix_chains) {
  Parsed parsed("int f(int x) { return x.a.b.c.d.e; }\n", 4);
  CHECK(parsed.reports(muc::DiagId::SemaUnsupported));
}

MU_TEST(parser, rejects_excessive_constraint_or_chains) {
  std::string text = "int f<T>() where T: A";
  for (int i = 0; i < 40; ++i) text += " | A";
  text += " { return 0; }\n";
  Parsed parsed(text, 8);
  CHECK(parsed.reports(muc::DiagId::ParseNestingTooDeep));
}

MU_TEST(parser, fstring_unicode_escape_is_literal_text) {
  Parsed parsed(R"(String f(int n) { return f"\u{1F600}{{{n}}}"; })");
  CHECK(!parsed.diag.has_errors());
  const auto* ret = static_cast<const muc::ast::ReturnStmt*>(
      statement_at(parsed.program.functions[0]->body, 0));
  const auto* value = static_cast<const muc::ast::FString*>(ret->value);
  CHECK_EQ(value->parts.size(), 3u);
  CHECK_EQ(value->parts[0].text, std::string("\xF0\x9F\x98\x80{"));
  CHECK(value->parts[1].is_expression);
  CHECK_EQ(value->parts[2].text, std::string("}"));
}

MU_TEST(parser, interpolation_requires_one_complete_expression) {
  Parsed parsed(R"(String f() { return f"{1 2}"; })");
  CHECK(parsed.reports(muc::DiagId::ParseExpectedToken));
}

MU_TEST(parser, interpolation_spans_and_literal_spellings_refer_to_original_source) {
  Parsed parsed("\nString f() { return f\"{123u}\"; }");
  CHECK(!parsed.diag.has_errors());
  const auto* ret = static_cast<const muc::ast::ReturnStmt*>(
      statement_at(parsed.program.functions[0]->body, 0));
  const auto* value = static_cast<const muc::ast::FString*>(ret->value);
  const auto* number = static_cast<const muc::ast::IntLiteral*>(value->parts[0].expression);
  const auto spelling = parsed.sources.text(number->span);
  CHECK_EQ(spelling, std::string_view("123u"));
  CHECK(number->text.data() == spelling.data());
}

MU_TEST(parser, function_type_span_covers_parameter_list_through_return_type) {
  Parsed parsed("int apply((int) => int noexcept callback) { return 0; }");
  CHECK(!parsed.diag.has_errors());
  const auto* type = parsed.program.functions[0]->params[0].type;
  CHECK(type->span.valid());
  CHECK_EQ(parsed.sources.text(type->span), std::string_view("(int) => int noexcept"));
}

MU_TEST(parser, trailing_const_qualifies_array_instead_of_element) {
  Parsed parsed("int f(int[2] const values) { return values[0]; }");
  CHECK(!parsed.diag.has_errors());
  const auto* array = static_cast<const muc::ast::ArrayType*>(
      parsed.program.functions[0]->params[0].type);
  CHECK(array->is_const);
  CHECK(!array->element->is_const);
}

MU_TEST(parser, accepts_prefix_increment_in_for_step) {
  Parsed parsed("int f() { for (int i = 0; i < 3; ++i) {} return 0; }");
  CHECK(!parsed.diag.has_errors());
  const auto* loop = static_cast<const muc::ast::ForStmt*>(
      statement_at(parsed.program.functions[0]->body, 0));
  CHECK(loop->step->kind == muc::ast::NodeKind::AssignStmt);
}

MU_TEST(parser, static_calls_can_stand_alone_without_binding_a_result) {
  Parsed parsed("struct Counter { byte _; static int reset() { return 0; } } "
                "int f() { Counter.reset(); return 0; }");
  CHECK(!parsed.diag.has_errors());
  CHECK(statement_at(parsed.program.functions[0]->body, 0)->kind ==
        muc::ast::NodeKind::ExprStmt);
}

MU_TEST(parser, qualified_array_type_starts_a_local_declaration) {
  Parsed parsed("unit pkg; struct Item { int x; } struct Holder { int[1] Item; } "
                "int f(Holder obj) { pkg.Item[] items = []; obj.Item[0] = 1; return 0; }");
  CHECK(!parsed.diag.has_errors());
  CHECK(statement_at(parsed.program.functions[0]->body, 0)->kind ==
        muc::ast::NodeKind::DeclStmt);
}

MU_TEST(parser, rejects_excessive_not_operator_nesting) {
  std::string text = "bool f() { return ";
  for (int i = 0; i < 300; ++i) text += "not ";
  text += "true; }\n";
  Parsed parsed(std::move(text));
  CHECK(parsed.reports(muc::DiagId::ParseNestingTooDeep));
}

MU_TEST(parser, rejects_excessive_if_expression_nesting) {
  std::string text = "int f() { return if true { 1 } ";
  for (int i = 0; i < 300; ++i) text += "else if true { 1 } ";
  text += "else { 1 }; }\n";
  Parsed parsed(std::move(text));
  CHECK(parsed.reports(muc::DiagId::ParseNestingTooDeep));
}

MU_TEST(parser, rejects_excessive_nested_constraint_nesting) {
  std::string text = "struct Box<T> where T: ";
  text.append(300, '(');
  text += "T";
  text.append(300, ')');
  text += " { T value; }\n";
  Parsed parsed(std::move(text));
  CHECK(parsed.reports(muc::DiagId::ParseNestingTooDeep));
}

MU_TEST(parser, rejects_excessive_else_if_statement_nesting) {
  std::string text = "int f() { ";
  for (int i = 0; i < 300; ++i) text += "if (true) {} else ";
  text += "if (true) {} return 0; }\n";
  Parsed parsed(std::move(text));
  CHECK(parsed.reports(muc::DiagId::ParseNestingTooDeep));
}

MU_TEST(parser, fstring_backslash_escaped_braces_remain_literal) {
  Parsed parsed(R"(String f() { return f"\{value\}"; })");
  CHECK(!parsed.diag.has_errors());
  const auto* ret = static_cast<const muc::ast::ReturnStmt*>(
      statement_at(parsed.program.functions[0]->body, 0));
  const auto* value = static_cast<const muc::ast::FString*>(ret->value);
  CHECK_EQ(value->parts.size(), 1u);
  CHECK_EQ(value->parts[0].text, std::string("{value}"));
}

MU_TEST(parser, accepts_multiline_unsafe_function_safety_docs) {
  Parsed parsed("/// # Safety\n"
                "/// The caller must ensure the integer argument is valid.\n"
                "unsafe int inc(int value) { return value + 1; }\n");
  CHECK(!parsed.diag.has_errors());
}

MU_TEST(parser, fstring_interpolation_ignores_braces_in_nested_block_comments) {
  Parsed parsed(R"(String f() { return f"{1 /* } /* { */ */ + 2}"; })");
  CHECK(!parsed.diag.has_errors());
  const auto* ret = static_cast<const muc::ast::ReturnStmt*>(
      statement_at(parsed.program.functions[0]->body, 0));
  const auto* value = static_cast<const muc::ast::FString*>(ret->value);
  CHECK_EQ(value->parts.size(), 1u);
  CHECK(value->parts[0].is_expression);
}

MU_TEST(parser, fstring_interpolation_accepts_nested_string_literals) {
  Parsed parsed(R"(String f() { return f"{ "}" }"; })");
  CHECK(!parsed.diag.has_errors());
  const auto* ret = static_cast<const muc::ast::ReturnStmt*>(
      statement_at(parsed.program.functions[0]->body, 0));
  const auto* value = static_cast<const muc::ast::FString*>(ret->value);
  CHECK_EQ(value->parts.size(), 1u);
  CHECK(value->parts[0].is_expression);
}

MU_TEST(parser, parses_unsafe_delegate_types) {
  Parsed parsed("type F = unsafe delegate (int) => int;\n"
                "type G = unsafe (int) => int;\n"
                "int main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.type_aliases.size(), 2u);
  const auto* delegate =
      static_cast<const muc::ast::FunctionType*>(parsed.program.type_aliases[0]->target);
  CHECK(delegate->is_delegate);
  CHECK(delegate->is_unsafe);
  const auto* function =
      static_cast<const muc::ast::FunctionType*>(parsed.program.type_aliases[1]->target);
  CHECK(!function->is_delegate);
  CHECK(function->is_unsafe);
}

MU_TEST(parser, rejects_chained_comparisons_but_allows_parentheses) {
  Parsed equality("bool f(bool a, bool b, bool c) { return a == b == c; }\n");
  CHECK(equality.reports(muc::DiagId::ParseUnexpectedToken));
  Parsed relational("bool f(int a, int b, int c) { return a < b < c; }\n");
  CHECK(relational.reports(muc::DiagId::ParseUnexpectedToken));
  Parsed mixed("bool f(int a, int b, int c) { return a < b == (c > 0); }\n");
  CHECK(mixed.reports(muc::DiagId::ParseUnexpectedToken));
  Parsed parenthesized("bool f(bool a, bool b, bool c) { return (a == b) == c; }\n");
  CHECK(!parenthesized.diag.has_errors());
  Parsed chained_is("bool f(bool a, bool b) { return a is bool == b; }\n");
  CHECK(chained_is.reports(muc::DiagId::ParseUnexpectedToken));
}

MU_TEST(parser, parses_interface_generic_constraints_and_value_params) {
  Parsed parsed("interface IMarker { int id(); }\n"
                "interface I<T, N: isize> where T: IMarker { T get(); isize len(); }\n"
                "int main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK_EQ(parsed.program.interfaces.size(), 2u);
  const muc::ast::InterfaceDecl* generic = parsed.program.interfaces[1];
  CHECK_EQ(generic->type_params.size(), 2u);
  CHECK_EQ(generic->value_params.size(), 2u);
  CHECK(!generic->value_params[0]);
  CHECK(generic->value_params[1]);
  CHECK_EQ(generic->type_constraints.size(), 2u);
  CHECK(generic->type_constraints[0] != nullptr);
  CHECK(generic->type_constraints[1] == nullptr);
}

MU_TEST(parser, parses_interface_and_extend_unsafe_methods) {
  Parsed parsed("interface I {\n"
                "    /// # Safety: caller must keep the object live.\n"
                "    unsafe int f();\n"
                "    /// # Safety: caller must keep the object live.\n"
                "    static unsafe int g();\n"
                "}\n"
                "struct S { int x; }\n"
                "extend S {\n"
                "    /// # Safety: caller must provide a live receiver.\n"
                "    unsafe int h() { return this.x; }\n"
                "}\n"
                "int main() { return 0; }\n");
  CHECK(!parsed.diag.has_errors());
  CHECK(parsed.program.interfaces[0]->methods[0].is_unsafe);
  CHECK(parsed.program.interfaces[0]->methods[1].is_unsafe);
  CHECK_EQ(parsed.program.extends.size(), 1u);
  CHECK_EQ(parsed.program.extends[0]->methods.size(), 1u);
  CHECK(parsed.program.extends[0]->methods[0]->is_unsafe);
}

MU_TEST(parser, parses_self_as_a_primary_type_name) {
  Parsed parsed("interface I { Self make() { return Self(); } }\n");
  CHECK(!parsed.diag.has_errors());
  const auto* ret = static_cast<const muc::ast::ReturnStmt*>(
      statement_at(parsed.program.interfaces[0]->methods[0].body, 0));
  CHECK(ret->value->kind == muc::ast::NodeKind::Call);
  const auto* call = static_cast<const muc::ast::CallExpr*>(ret->value);
  CHECK(call->callee->kind == muc::ast::NodeKind::TypeName);
  const auto* type_name = static_cast<const muc::ast::TypeNameExpr*>(call->callee);
  CHECK(type_name->type->kind == muc::ast::NodeKind::NamedType);
  CHECK_EQ(parsed.name(static_cast<const muc::ast::NamedType*>(type_name->type)->name),
           std::string_view("Self"));
}
