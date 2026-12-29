// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      unit tests for LLVM codegen (IR shape and the data layout contract)
// not:       object emission or linking (covered by the CLI build test)
// pass:      tests
// concept:   LLVM codegen

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

#include "base/string_interner.hpp"
#include "codegen/llvm_codegen.hpp"
#include "config/target_info.hpp"
#include "diag/diagnostic_sink.hpp"
#include "hir/hir_builder.hpp"
#include "mir/mir_lower.hpp"
#include "source/source_manager.hpp"
#include "syntax/ast/ast.hpp"
#include "syntax/lex/lexer.hpp"
#include "syntax/parse/parser.hpp"
#include "string_test_prelude.hpp"
#include "test_framework.hpp"
#include "types/type_table.hpp"

namespace {

struct Emitted {
  muc::SourceManager sources;
  muc::DiagnosticSink diag;
  muc::StringInterner interner;
  muc::TargetInfo target;
  muc::TypeTable types;
  muc::CodegenResult result;

  explicit Emitted(std::string text, muc::TargetInfo requested_target = muc::host_target(),
                   std::filesystem::path output_path = {},
                   muc::OptLevel opt = muc::OptLevel::O0, bool debug_info = false,
                   bool single_thread = false, bool debug_allocator = false,
                   bool unwind_exceptions = false)
      : target(std::move(requested_target)), types(target) {
    if (muctest::needs_string_prelude(text)) {
      text = std::string(muctest::kStringPrelude) + text;
    }
    const muc::FileId file = sources.add_file("test.mu", std::move(text));
    const muc::TokenStream tokens = muc::Lexer(sources, file, diag).tokenize();
    muc::Parser parser(tokens, sources, interner, diag);
    muc::ast::Program program = parser.parse_program();
    muc::HirBuilder hir_builder(program, sources, interner, types, diag);
    muc::hir::HirUnit hir = hir_builder.build();
    muc::mir::MirUnit mir =
        muc::MirLowering(hir, types, interner, true, true, true, true, unwind_exceptions)
            .lower();
    result = muc::codegen_llvm(mir, types, target, interner, sources, output_path, opt,
                               debug_info, false, single_thread, debug_allocator);
  }
};

// Pending-mode exception state is task-local on task-runtime hosts (fetched through
// muc_task_exc_state()) and a TLS struct global elsewhere; the old per-field TLS globals
// must be gone on both paths.
void check_pending_exc_state(const Emitted& emitted) {
  CHECK(emitted.result.ir.find("muc.exc_state") != std::string::npos);
  CHECK(emitted.result.ir.find("muc_exc_pending") == std::string::npos);
  if (emitted.target.supports_task_runtime()) {
    CHECK(emitted.result.ir.find("@muc_task_exc_state") != std::string::npos);
  } else {
    CHECK(emitted.result.ir.find("@muc_task_exc_state") == std::string::npos);
  }
}

}  // namespace

MU_TEST(codegen, emits_static_unit_data_global) {
  Emitted emitted(
      "const int[3] T = [1, 2, 3];\n"
      "int main() { return T[1] - 2; }\n");
  CHECK(!emitted.diag.has_errors());
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("constant [3 x i32] [i32 1, i32 2, i32 3]") !=
        std::string::npos);
}

MU_TEST(codegen, emits_minimal_main) {
  Emitted emitted("int main() { return 0; }\n");
  CHECK(!emitted.diag.has_errors());
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;

  CHECK(emitted.result.ir.find("define i32 @main()") != std::string::npos);
  CHECK(emitted.result.ir.find("ret i32 0") != std::string::npos);
  CHECK(emitted.result.ir.find("target triple = \"" + emitted.target.triple + "\"") !=
        std::string::npos);
}

MU_TEST(codegen, target_info_data_layout_matches_llvm) {
  Emitted emitted("int main() { return 0; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(muc::data_layout_matches(emitted.target.data_layout,
                                 emitted.result.llvm_data_layout));
}

MU_TEST(codegen, lowers_locals_and_control_flow) {
  Emitted emitted("int f(bool c) { int x = 1; return if c { x } else { 2 }; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("alloca i32") != std::string::npos);
  CHECK(emitted.result.ir.find("br i1") != std::string::npos);
  CHECK(emitted.result.ir.find("define i32 @f(i8") != std::string::npos);
}

MU_TEST(codegen, opt_levels_promote_locals) {
  const std::string source = "int main() { int x = 1; x = x + 1; return x; }\n";
  Emitted o0(source);
  CHECK(o0.result.ok);
  if (o0.result.ok) {
    CHECK(o0.result.ir.find("alloca i32") != std::string::npos);
  }
  for (const muc::OptLevel level :
       {muc::OptLevel::O1, muc::OptLevel::O2, muc::OptLevel::O3}) {
    Emitted optimized(source, muc::host_target(), {}, level);
    CHECK(optimized.result.ok);
    if (optimized.result.ok) {
      CHECK(optimized.result.ir.find("alloca i32") == std::string::npos);
    }
  }
}

MU_TEST(codegen, oversized_function_skips_optimization) {
  // Above the instruction budget the middle-end/backend fall back to optnone so a
  // pathological single function cannot make release compilation superlinear.
  std::string source = "int main() { int a = 0;\n";
  for (int i = 0; i < 10000; ++i) source += "a = a + 1;\n";
  source += "return a & 1; }\n";
  Emitted emitted(source, muc::host_target(), {}, muc::OptLevel::O2);
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("define i32 @main()") != std::string::npos);
  CHECK(emitted.result.ir.find("optnone") != std::string::npos);
  CHECK(emitted.result.ir.find("noinline") != std::string::npos);
}

MU_TEST(codegen, emits_debug_variables_for_params_and_locals) {
  Emitted emitted(
      "struct Point { int x; int y; }\n"
      "int pick(Point muc_p, int* muc_q) {\n"
      "  int muc_total = muc_p.x + muc_p.y;\n"
      "  // SAFETY: muc_q points at a live int owned by the caller.\n"
      "  unsafe { muc_total = muc_total + *muc_q; }\n"
      "  return muc_total;\n"
      "}\n"
      "int main() { int v = 3; Point pt = {1, 2}; return pick(pt, &v) - 6; }\n",
      muc::host_target(), {}, muc::OptLevel::O0, /*debug_info=*/true);
  CHECK(!emitted.diag.has_errors());
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  const std::string& ir = emitted.result.ir;
  CHECK(ir.find("!DILocalVariable(name: \"muc_p\", arg: 1") != std::string::npos);
  CHECK(ir.find("!DILocalVariable(name: \"muc_q\", arg: 2") != std::string::npos);
  CHECK(ir.find("!DILocalVariable(name: \"muc_total\"") != std::string::npos);
  CHECK(ir.find("!DIBasicType(name: \"int\", size: 32, encoding: DW_ATE_signed)") !=
        std::string::npos);
  CHECK(ir.find("!DIDerivedType(tag: DW_TAG_pointer_type") != std::string::npos);
  CHECK(ir.find("!DICompositeType(tag: DW_TAG_structure_type, name: \"Point\"") !=
        std::string::npos);
  CHECK(ir.find("!DIDerivedType(tag: DW_TAG_member, name: \"x\"") != std::string::npos);
  CHECK(ir.find("#dbg_declare(") != std::string::npos ||
        ir.find("llvm.dbg.declare") != std::string::npos);
}

MU_TEST(codegen, emits_debug_composite_types) {
  Emitted emitted(
      "enum Color { Red, Green }\n"
      "struct Holder { Color c; int[3] values; }\n"
      "int main() { const int fixed = 3; Holder h = {}; return fixed - 3; }\n",
      muc::host_target(), {}, muc::OptLevel::O0, /*debug_info=*/true);
  CHECK(!emitted.diag.has_errors());
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  const std::string& ir = emitted.result.ir;
  CHECK(ir.find("!DICompositeType(tag: DW_TAG_structure_type, name: \"Holder\"") !=
        std::string::npos);
  CHECK(ir.find("!DICompositeType(tag: DW_TAG_enumeration_type, name: \"Color\"") !=
        std::string::npos);
  CHECK(ir.find("!DICompositeType(tag: DW_TAG_array_type") != std::string::npos);
  CHECK(ir.find("!DIEnumerator(name: \"Red\"") != std::string::npos);
  CHECK(ir.find("!DIDerivedType(tag: DW_TAG_member, name: \"c\"") != std::string::npos);
  CHECK(ir.find("!DIDerivedType(tag: DW_TAG_member, name: \"values\"") != std::string::npos);
  CHECK(ir.find("!DIDerivedType(tag: DW_TAG_const_type") != std::string::npos);
}

MU_TEST(codegen, emits_debug_dynamic_array_header) {
  Emitted emitted(
      "int main() {\n"
      "  int[] values = [1, 2, 3];\n"
      "  return values[0] - 1;\n"
      "}\n",
      muc::host_target(), {}, muc::OptLevel::O0, /*debug_info=*/true);
  CHECK(!emitted.diag.has_errors());
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  const std::string& ir = emitted.result.ir;
  // T[] points at the RC block header {rc, len, data...}; the header is described as a
  // structure with a flexible array member rather than an opaque pointer.
  CHECK(ir.find("!DICompositeType(tag: DW_TAG_structure_type, name: \"muc_array<int>\"") !=
        std::string::npos);
  CHECK(ir.find("!DIDerivedType(tag: DW_TAG_member, name: \"rc\"") != std::string::npos);
  CHECK(ir.find("!DIDerivedType(tag: DW_TAG_member, name: \"len\"") != std::string::npos);
  CHECK(ir.find("!DIDerivedType(tag: DW_TAG_member, name: \"data\"") != std::string::npos);
  CHECK(ir.find("!DISubrange(count: -1") != std::string::npos);
}

MU_TEST(codegen, emits_debug_lexical_blocks) {
  Emitted emitted(
      "int main() {\n"
      "  int outer = 1;\n"
      "  {\n"
      "    int inner = 2;\n"
      "    outer = outer + inner;\n"
      "  }\n"
      "  return outer - 3;\n"
      "}\n",
      muc::host_target(), {}, muc::OptLevel::O0, /*debug_info=*/true);
  CHECK(!emitted.diag.has_errors());
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  const std::string& ir = emitted.result.ir;
  const auto scope_id_of = [&](const std::string& name) -> std::string {
    const std::size_t at = ir.find("name: \"" + name + "\"");
    if (at == std::string::npos) return {};
    const std::size_t scope_at = ir.find("scope: !", at);
    if (scope_at == std::string::npos) return {};
    std::size_t end = scope_at + 8;
    while (end < ir.size() && ir[end] >= '0' && ir[end] <= '9') ++end;
    return ir.substr(scope_at + 8, end - (scope_at + 8));
  };
  const std::string outer_scope = scope_id_of("outer");
  const std::string inner_scope = scope_id_of("inner");
  CHECK(!outer_scope.empty());
  CHECK(!inner_scope.empty());
  // A top-level local stays on the subprogram; a block local belongs to a nested lexical block.
  CHECK(outer_scope != inner_scope);
  CHECK(ir.find("!" + outer_scope + " = distinct !DISubprogram(") != std::string::npos);
  CHECK(ir.find("!" + inner_scope + " = distinct !DILexicalBlock(scope: !" + outer_scope +
                ", ") != std::string::npos);
  // Statements inside the block are located in its scope so the block gets a PC range.
  CHECK(ir.find("!DILocation(") != std::string::npos);
  CHECK(ir.find("scope: !" + inner_scope + ")") != std::string::npos);
}

MU_TEST(codegen, emits_anonymous_union_debug_as_unnamed) {
  Emitted emitted(
      "struct S { union { int i; float f; }; int tag; }\n"
      "int main() { S s = {}; s.i = 3; return s.i; }\n",
      muc::host_target(), {}, muc::OptLevel::O0, /*debug_info=*/true);
  CHECK(!emitted.diag.has_errors());
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  const std::string& ir = emitted.result.ir;
  // C-compatible DWARF: an unnamed member of an unnamed union type, so debuggers
  // promote the members; no synthetic `$anon$` names leak into the DI metadata.
  CHECK(ir.find("$anon$") == std::string::npos);
  CHECK(ir.find("!DICompositeType(tag: DW_TAG_union_type, file:") != std::string::npos);
  CHECK(ir.find("!DIDerivedType(tag: DW_TAG_member, file:") != std::string::npos);
  CHECK(ir.find("name: \"i\"") != std::string::npos);
}

MU_TEST(codegen, emits_debug_handle_structs) {
  Emitted emitted(
      "interface I { int f(); }\n"
      "type Get = delegate () => int;\n"
      "int consume(dynamic I value, Get callback) { return 0; }\n"
      "int main() { return 0; }\n",
      muc::host_target(), {}, muc::OptLevel::O0, /*debug_info=*/true);
  CHECK(!emitted.diag.has_errors());
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  const std::string& ir = emitted.result.ir;
  CHECK(ir.find("!DICompositeType(tag: DW_TAG_structure_type, name: \"delegate\"") !=
        std::string::npos);
  CHECK(ir.find("!DIDerivedType(tag: DW_TAG_member, name: \"code\"") != std::string::npos);
  CHECK(ir.find("!DIDerivedType(tag: DW_TAG_member, name: \"env\"") != std::string::npos);
  CHECK(ir.find("name: \"dynamic I\"") != std::string::npos);
  CHECK(ir.find("!DIDerivedType(tag: DW_TAG_member, name: \"data\"") != std::string::npos);
  CHECK(ir.find("!DIDerivedType(tag: DW_TAG_member, name: \"itable\"") != std::string::npos);
  CHECK(ir.find("!DIDerivedType(tag: DW_TAG_member, name: \"tag\"") != std::string::npos);
}

MU_TEST(codegen, emits_debug_variant_and_function_pointer_types) {
  Emitted emitted(
      "variant Pick { Some int; None; }\n"
      "int take((int) => int f, int x) { return f(x); }\n"
      "int main() { Pick p = Pick.Some(3); return 0; }\n",
      muc::host_target(), {}, muc::OptLevel::O0, /*debug_info=*/true);
  CHECK(!emitted.diag.has_errors());
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  const std::string& ir = emitted.result.ir;
  CHECK(ir.find("!DICompositeType(tag: DW_TAG_structure_type, name: \"Pick\"") !=
        std::string::npos);
  CHECK(ir.find("!DICompositeType(tag: DW_TAG_union_type") != std::string::npos);
  CHECK(ir.find("name: \"Pick.Some\"") != std::string::npos);
  CHECK(ir.find("tag: DW_TAG_member, name: \"payload\"") != std::string::npos);
  // The function pointer describes its pointee signature instead of an opaque type.
  CHECK(ir.find("DW_TAG_unspecified_type, name: \"fn pointer\"") == std::string::npos);
}

MU_TEST(codegen, omits_debug_info_when_disabled) {
  Emitted emitted("int main() { int value = 3; return value; }\n", muc::host_target(), {},
                  muc::OptLevel::O0, /*debug_info=*/false);
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("!DILocalVariable") == std::string::npos);
  CHECK(emitted.result.ir.find("!DIBasicType") == std::string::npos);
  CHECK(emitted.result.ir.find("dbg.declare") == std::string::npos);
}

MU_TEST(codegen, lowers_explicit_casts) {
  Emitted narrowed("int main() { int x = 300; byte b = x as byte; return b - 44; }\n");
  CHECK(narrowed.result.ok);
  if (narrowed.result.ok) CHECK(narrowed.result.ir.find("trunc i32") != std::string::npos);

  Emitted floating("int main() { double d = 3.0; return d as int; }\n");
  CHECK(floating.result.ok);
  if (floating.result.ok) {
    CHECK(floating.result.ir.find("fptosi") != std::string::npos);
  }
}

MU_TEST(codegen, lowers_pointer_arithmetic) {
  Emitted emitted(
      "int f() { int[4] a = [1, 2, 3, 4]; int* p = &a[1]; // SAFETY: in bounds\n"
      " unsafe { return *(p + 1); } }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("getelementptr inbounds i32, ptr") != std::string::npos);
}

MU_TEST(codegen, lowers_deref_assignment) {
  Emitted emitted(
      "int f() { int x = 1; int* p = &x; // SAFETY: p is live\n"
      " unsafe { *p = 5; return x; } }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("load ptr") != std::string::npos);
  CHECK(emitted.result.ir.find("store i32 5") != std::string::npos);
}

MU_TEST(codegen, lowers_pointer_member_access_and_indexing) {
  Emitted emitted(
      "struct P { int x, y; }\n"
      "int f() { P p = {3, 4}; P* q = &p; // SAFETY: q points at p\n"
      " unsafe { return q->x + q[0].y; } }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("icmp eq ptr") != std::string::npos);
  CHECK(emitted.result.ir.find("getelementptr inbounds") != std::string::npos);
}

MU_TEST(codegen, lowers_struct_constructors) {
  Emitted emitted(
      "struct Point { int x, y; Point(int a, int b) { x = a; y = b; } }\n"
      "int f() { Point p = Point(4, 5); return p.x; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("Point.__ctor") != std::string::npos);
  CHECK(emitted.result.ir.find("call void @Point.__ctor") != std::string::npos);
}

MU_TEST(codegen, lowers_struct_methods) {
  Emitted emitted(
      "struct Point { int x, y; int sum() const { return x + y; } }\n"
      "int f() { Point p = {1, 2}; return p.sum(); }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("Point.sum") != std::string::npos);
  CHECK(emitted.result.ir.find("define i32 @Point.sum(ptr") != std::string::npos);
}

MU_TEST(codegen, lowers_match_to_branches) {
  Emitted emitted(
      "int f(int x) { match x { 0: { return 10; } _: { return 12; } } }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("icmp eq i32") != std::string::npos);
  CHECK(emitted.result.ir.find("br i1") != std::string::npos);
}

MU_TEST(codegen, declares_variadic_extern_functions) {
  Emitted emitted(
      "extern int _snprintf(byte* buffer, isize count, byte* format, ...);\n"
      "int main() { byte[8] buf = [0, 0, 0, 0, 0, 0, 0, 0]; "
      "byte[3] fmt = [37, 100, 0]; // SAFETY: buffer is large enough\n"
      "unsafe { return _snprintf(&buf[0], 8, &fmt[0], 42); } }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("declare i32 @_snprintf(ptr, i64, ptr, ...)") !=
        std::string::npos);
}

MU_TEST(codegen, emits_export_variable_initializers) {
  Emitted emitted(
      "export int counter = 7; export double ratio = 1.5; export bool flag = true;\n"
      "int main() { // SAFETY: single-threaded access\n"
      " unsafe { return counter - 7; } }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("@counter = global i32 7") != std::string::npos);
  CHECK(emitted.result.ir.find("@ratio = global double 1.5") != std::string::npos);
  CHECK(emitted.result.ir.find("@flag = global i8 1") != std::string::npos);
}

MU_TEST(codegen, defines_export_variables) {
  Emitted emitted(
      "export int counter;\n"
      "int main() { // SAFETY: single-threaded access\n"
      " unsafe { counter = 5; return counter - 5; } }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("@counter = global i32 0") != std::string::npos);
}

MU_TEST(codegen, reads_and_writes_extern_variables) {
  Emitted emitted(
      "extern int _commode;\n"
      "int main() { // SAFETY: no side effects\n"
      " unsafe { int v = _commode; _commode = v; } return 0; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("external global i32") != std::string::npos);
  CHECK(emitted.result.ir.find("load i32, ptr @_commode") != std::string::npos);
  CHECK(emitted.result.ir.find("store i32") != std::string::npos);
}

MU_TEST(codegen, declares_and_calls_extern_functions) {
  Emitted emitted(
      "extern int abs(int x);\n"
      "int main() { // SAFETY: abs has no preconditions\n"
      " unsafe { return abs(-5) - 5; } }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("declare i32 @abs(i32)") != std::string::npos);
  CHECK(emitted.result.ir.find("call i32 @abs") != std::string::npos);
}

MU_TEST(codegen, lowers_string_literals) {
  Emitted emitted(
      "int main() { String a = \"hi\"; String b = a; b = \"bye\"; return 0; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  // Literals are static bytes passed to the prelude factory; the compiler no longer
  // emits String layout or runtime hooks of its own.
  CHECK(emitted.result.ir.find(".muc.cstr") != std::string::npos);
  CHECK(emitted.result.ir.find("String.__from_static") != std::string::npos);
  CHECK(emitted.result.ir.find("muc_rt_string_retain") == std::string::npos);
}

MU_TEST(codegen, emits_generic_function_instances) {
  Emitted emitted(
      "T max<T>(T a, T b) { return if a > b { a } else { b }; }\n"
      "int main() { int x = max(3, 7); long y = max(10L, 4L); "
      "return x - 7 + (y as int) - 10; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("max$") != std::string::npos);
}

MU_TEST(codegen, lowers_option_result) {
  Emitted emitted(
      "Option<int> add_one(Option<int> o) { int v = o?; return Some(v + 1); }\n"
      "int main() { Option<int> a = add_one(Some(4)); "
      "match a { Some(x): { return x - 5; } None: { return 1; } } }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("icmp eq i32") != std::string::npos);
  CHECK(emitted.result.ir.find("@add_one") != std::string::npos);
}

MU_TEST(codegen, lowers_dynamic_upcasts) {
  Emitted emitted(
      "interface I { int id() const; }\n"
      "interface J : I { int size() const; }\n"
      "class Box : J { int v; Box(int x) { v = x; } int id() const { return v; } "
      "int size() const { return 1; } }\n"
      "int main() { Box b = new Box(6); dynamic J j = b; dynamic I i = j; "
      "return i.id() - 6; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("muc_iface_") != std::string::npos);
}

MU_TEST(codegen, lowers_dynamic_is_and_as) {
  Emitted emitted(
      "interface I { int get() const; }\n"
      "const class A : I, Exception { private int v; A(int x) { v = x; } int get() const { return v; } }\n"
      "int main() { A a = new A(5); dynamic I d = a; A e = d as A; "
      "return if d is A { 1 } else { 0 }; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("icmp eq i64") != std::string::npos);
  CHECK(emitted.result.ir.find("cast.ok") != std::string::npos);
}

MU_TEST(codegen, builds_interface_tables_for_interface_catch) {
  Emitted emitted(
      "interface I { int get() const; }\n"
      "const class C : I, Exception { private int v; C(int x) { v = x; } int get() const { return v; } }\n"
      "int main() { try { throw new C(9); } catch (I e) { return e.get() - 9; } }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("muc_iface_") != std::string::npos);
  CHECK(emitted.result.ir.find(".iface.vtable") != std::string::npos);
}

MU_TEST(codegen, lowers_exceptions_without_setjmp) {
  Emitted emitted(
      "const class E : Exception { private int v; E(int x) { v = x; } int get() const { return v; } }\n"
      "int f(int x) { try { throw new E(x); } catch (E e) { return e.get(); } }\n"
      "int main() { return f(-2); }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  check_pending_exc_state(emitted);
  CHECK(emitted.result.ir.find("@setjmp") == std::string::npos);
}

MU_TEST(codegen, lowers_dynamic_interface_dispatch) {
  Emitted emitted(
      "interface Shape { int area() const; }\n"
      "class R : Shape { int v; R(int x) { v = x; } int area() const { return v; } }\n"
      "int apply(dynamic Shape s) { return s.area(); }\n"
      "int main() { R r = new R(7); return apply(r) - 7; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find(".vtable") != std::string::npos);
  CHECK(emitted.result.ir.find("load ptr, ptr") != std::string::npos);
}

MU_TEST(codegen, releases_dynamic_interface_values) {
  Emitted emitted(
      "interface I { int get() const; }\n"
      "const class C : I, Exception { private int v; C(int x) { v = x; } int get() const { return v; } }\n"
      "int helper() { C c = new C(1); dynamic I d = c; return d.get(); }\n"
      "int main() { return helper(); }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("dyn.release") != std::string::npos);
  CHECK(emitted.result.ir.find("extractvalue") != std::string::npos);
}

MU_TEST(codegen, lowers_classes) {
  Emitted emitted(
      "class C { int x; C(int v) { x = v; } int get() const { return x; } }\n"
      "int f() { C c = new C(5); return c.get(); }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("call ptr @muc_rt_alloc") != std::string::npos);
  CHECK(emitted.result.ir.find("call ptr @muc_rt_alloc(i64 24, i64 8)") !=
        std::string::npos);
}

MU_TEST(codegen, oom_raise_uses_static_payload_and_null_check) {
  Emitted emitted(
      "class C { int x; C(int v) { x = v; } }\n"
      "int f() { C c = new C(5); return c.x; }\n"
      "int main() { return f() - 5; }\n",
      muc::host_target(), {}, muc::OptLevel::O0, false, false, false,
      /*unwind_exceptions=*/true);
  CHECK(!emitted.diag.has_errors());
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  const std::string& ir = emitted.result.ir;
  // `new` checks the allocator result and branches to the OOM path.
  CHECK(ir.find("icmp eq ptr") != std::string::npos);
  CHECK(ir.find("check.ok") != std::string::npos);
  // The OOM payload is a static immortal object; raising it allocates nothing.
  CHECK(ir.find("@__muc_oom_object = internal constant") != std::string::npos);
  CHECK(ir.find("@muc_rt_throw_oom") != std::string::npos ||
        ir.find("void @muc_rt_throw_oom") != std::string::npos);
  CHECK(ir.find("muc_rt_throw_oom(ptr @__muc_type_") != std::string::npos);
  CHECK(ir.find("ptr @__muc_oom_object") != std::string::npos);
  // Static objects carry the header flag bit and the RC hooks skip them.
  CHECK(ir.find("and i32") != std::string::npos);
  CHECK(ir.find("i64 12") != std::string::npos);
}

MU_TEST(codegen, emits_class_reference_counting_hooks) {
  Emitted emitted(
      "class C { int x; C(int v) { x = v; } }\n"
      "int f() { C a = new C(1); C b = a; b = new C(2); return 0; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("@muc_rt_retain") != std::string::npos);
  CHECK(emitted.result.ir.find("muc_rt_drop_") != std::string::npos);
  CHECK(emitted.result.ir.find("call ptr @muc_rt_alloc") != std::string::npos);
  CHECK(emitted.result.ir.find("call void @muc_rt_free") != std::string::npos);
}

MU_TEST(codegen, debug_allocator_adds_redzones) {
  const char* source =
      "class C { int x; C(int v) { x = v; } }\n"
      "int f() { C c = new C(1); return 0; }\n";
  Emitted debug(source, muc::host_target(), {}, muc::OptLevel::O0, false, false, true);
  CHECK(debug.result.ok);
  if (!debug.result.ok) return;
  CHECK(debug.result.ir.find("@muc_rt_redzone") != std::string::npos);
  CHECK(debug.result.ir.find("@muc_rt_quarantine") != std::string::npos);
  CHECK(debug.result.ir.find("@muc_rt_quarantine_index") != std::string::npos);
  CHECK(debug.result.ir.find("@muc_rt_live_allocations") != std::string::npos);
  CHECK(debug.result.ir.find("@muc_rt_live_bytes") != std::string::npos);
  CHECK(debug.result.ir.find("@muc_rt_leak_report") != std::string::npos);
  CHECK(debug.result.ir.find("double.free") != std::string::npos);
  CHECK(debug.result.ir.find("define ptr @muc_rt_alloc(ptr") == std::string::npos);
  CHECK(debug.result.ir.find("@muc_rt_alloc") != std::string::npos);
  CHECK(debug.result.ir.find("define void @muc_rt_free(ptr") != std::string::npos);
  Emitted release(source, muc::host_target(), {}, muc::OptLevel::O0, false, false, false);
  CHECK(release.result.ok);
  if (!release.result.ok) return;
  CHECK(release.result.ir.find("@muc_rt_redzone") == std::string::npos);
  CHECK(release.result.ir.find("@muc_rt_quarantine") == std::string::npos);
  CHECK(release.result.ir.find("@muc_rt_live_allocations") == std::string::npos);
  CHECK(release.result.ir.find("@muc_rt_leak_report") == std::string::npos);
  CHECK(release.result.ir.find("@muc_rt_alloc") != std::string::npos);
}

MU_TEST(codegen, emits_weak_reference_hooks) {
  Emitted emitted("int main() { return 0; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("@muc_rt_weak_retain") != std::string::npos);
  CHECK(emitted.result.ir.find("@muc_rt_weak_release") != std::string::npos);
  CHECK(emitted.result.ir.find("@muc_rt_weak_upgrade") != std::string::npos);
}

MU_TEST(codegen, calls_class_destructors_and_drops_fields) {
  Emitted emitted(
      "class Flag { int v; Flag() { v = 0; } void bump() { v = v + 1; } }\n"
      "class C { Flag f; C(Flag p) { f = p; } ~C() { f.bump(); } }\n"
      "int f() { Flag x = new Flag(); C c = new C(x); return 0; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("@C.__dtor") != std::string::npos);
  CHECK(emitted.result.ir.find("call void @C.__dtor") != std::string::npos);
  CHECK(emitted.result.ir.find("muc_rt_drop_") != std::string::npos);
}

MU_TEST(codegen, lowers_variant_match) {
  Emitted emitted(
      "variant V { A; B int; }\n"
      "int f(V v) { match v { V.A: { return 1; } V.B(x): { return x + 1; } } }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("icmp eq i32") != std::string::npos);
  CHECK(emitted.result.ir.find("getelementptr i8, ptr") != std::string::npos);
}

MU_TEST(codegen, lowers_variants) {
  Emitted emitted(
      "variant V { A; B int; Pair int, int; }\n"
      "int f() { V b = V.B(3); return (sizeof(V) as int) - 12; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("[3 x i32]") != std::string::npos);
}

MU_TEST(codegen, lowers_for_reference_bindings) {
  Emitted emitted(
      "int main() { int[3] a = [1, 2, 3]; for ref x in a { x = x * 2; } "
      "return a[0] - 2; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("getelementptr inbounds") != std::string::npos);
}

MU_TEST(codegen, lowers_layout_modifiers) {
  Emitted emitted(
      "packed struct P { byte a; int b; }\n"
      "align(16) struct A { int x; }\n"
      "int f() { P p = {1, 2}; A a = {3}; return p.b + a.x; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("<{ i8, i32 }>") != std::string::npos);
  CHECK(emitted.result.ir.find("[12 x i8]") != std::string::npos);
}

MU_TEST(codegen, lowers_unions) {
  Emitted emitted(
      "union U { int i; float f; }\n"
      "int f() { U u = {7}; return u.i; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("[1 x i32]") != std::string::npos);
}

MU_TEST(codegen, aligns_union_c_abi_coercion_slots) {
  Emitted emitted(
      "union U { int i; float f; }\n"
      "export U make_u(int i) noexcept { U u = { i }; return u; }\n"
      "export int read_u(U u) noexcept { return u.i; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  // A union's aligned raw storage keeps its natural alignment in the LLVM type; coercion
  // temporaries must not fall back to an align-1 byte array (03/17 C ABI).
  CHECK(emitted.result.ir.find("alloca [1 x i32], align 1") == std::string::npos);
  CHECK(emitted.result.ir.find("alloca [1 x i32], align 4") != std::string::npos);
}

MU_TEST(codegen, lowers_enums) {
  Emitted emitted(
      "enum Color { Red, Green = 3 }\n"
      "int f() { Color c = Color.Green; return if c == Color.Green { 0 } else { 1 }; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("icmp eq i32") != std::string::npos);
}

MU_TEST(codegen, lowers_structs_and_fields) {
  Emitted emitted(
      "struct Point { int x, y; }\n"
      "int f() { Point p = {1}; p.y = 2; return p.x + p.y; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("alloca { i32, i32 }") != std::string::npos);
  CHECK(emitted.result.ir.find("getelementptr") != std::string::npos);
}

MU_TEST(codegen, lowers_pointer_deref_with_null_check) {
  Emitted emitted(
      "int f() { int x = 7; int* p = &x; // SAFETY: x is alive here\n"
      " unsafe { return *p; } }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("check.ok") != std::string::npos);
  check_pending_exc_state(emitted);
  CHECK(emitted.result.ir.find("icmp eq ptr") != std::string::npos);
  CHECK(emitted.result.ir.find("load i32") != std::string::npos);
}

MU_TEST(codegen, folds_sizeof_to_a_constant) {
  Emitted emitted("isize f() { return sizeof(int); }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("ret i64 4") != std::string::npos);
}

MU_TEST(codegen, safety_checks_raise_instead_of_aborting) {
  Emitted emitted(
      "int main() { int[2] a = [1, 2]; try { return a[5]; } "
      "catch (IndexException e) { return 3; } }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("call void @muc_rt_bounds_fail") == std::string::npos);
  check_pending_exc_state(emitted);
}

MU_TEST(codegen, lowers_array_access_and_bounds) {
  Emitted emitted("int f() { int[3] a = [1, 2, 3]; return a[1]; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("[3 x i32]") != std::string::npos);
  CHECK(emitted.result.ir.find("getelementptr inbounds") != std::string::npos);
  CHECK(emitted.result.ir.find("check.ok") != std::string::npos);
  CHECK(emitted.result.ir.find("@muc_rt_bounds_fail") != std::string::npos);
  CHECK(emitted.result.ir.find("@abort") != std::string::npos);
}

MU_TEST(codegen, lowers_loops) {
  Emitted emitted(
      "int sum(int n) {\n"
      "    int s = 0;\n"
      "    int i = 0;\n"
      "    while (i < n) { s = s + i; i = i + 1; }\n"
      "    return s;\n"
      "}\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("icmp slt i32") != std::string::npos);
  CHECK(emitted.result.ir.find("br label %bb") != std::string::npos);  // the back edge
}

MU_TEST(codegen, lowers_calls_and_widening) {
  Emitted emitted("int g(int a) { return a; }\nlong f(int x) { return x; }\nint h() { return g(3); }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("sext i32") != std::string::npos);
  CHECK(emitted.result.ir.find("call i32 @g(i32 3)") != std::string::npos);
}

MU_TEST(codegen, task_safepoints_only_on_task_runtime_targets) {
  Emitted host("int f(int x) { return x + 1; }\n");
  CHECK(host.result.ok);
  if (!host.result.ok) return;
  if (muc::host_target().supports_task_runtime()) {
    CHECK(host.result.ir.find("@muc_task_stack_check") != std::string::npos);
  } else {
    CHECK(host.result.ir.find("@muc_task_stack_check") == std::string::npos);
  }
#ifdef MUC_TEST_AARCH64_TARGET
  const auto arm = muc::parse_target("aarch64-unknown-linux-gnu");
  CHECK(arm.has_value());
  if (arm.has_value()) {
    Emitted emitted("int f(int x) { return x + 1; }\n", arm.value());
    CHECK(emitted.result.ok);
    if (emitted.result.ok) {
      CHECK(emitted.result.ir.find("@muc_task_stack_check") != std::string::npos);
    }
  }
  const auto apple = muc::parse_target("aarch64-apple-darwin");
  CHECK(apple.has_value());
  if (apple.has_value()) {
    Emitted emitted("int f(int x) { return x + 1; }\n", apple.value());
    CHECK(emitted.result.ok);
    if (emitted.result.ok) {
      CHECK(emitted.result.ir.find("@muc_task_stack_check") != std::string::npos);
    }
  }
  const auto apple_x64 = muc::parse_target("x86_64-apple-darwin");
  CHECK(apple_x64.has_value());
  if (apple_x64.has_value()) {
    Emitted emitted("int f(int x) { return x + 1; }\n", apple_x64.value());
    CHECK(emitted.result.ok);
    if (emitted.result.ok) {
      CHECK(emitted.result.ir.find("@muc_task_stack_check") == std::string::npos);
    }
  }
#endif
}

#ifdef MUC_TEST_AARCH64_TARGET
MU_TEST(codegen, emits_for_non_host_aarch64_target) {
  const auto target = muc::parse_target("aarch64-unknown-linux-gnu");
  CHECK(target.has_value());
  if (!target.has_value()) return;
  Emitted emitted("int main() { return 0; }\n", target.value());
  CHECK(emitted.result.ok);
  if (emitted.result.ok) {
    CHECK(emitted.result.ir.find("target triple = \"aarch64-unknown-linux-gnu\"") !=
          std::string::npos);
  }
}
#endif

#ifdef __linux__
MU_TEST(codegen, reports_object_output_write_errors) {
  Emitted emitted("int main() { return 0; }\n", muc::host_target(), "/dev/full");
  CHECK(!emitted.result.ok);
  CHECK(!emitted.result.error.empty());
}
#endif

MU_TEST(codegen, reference_count_release_hooks_guard_underflow) {
  Emitted emitted("int main() { return 0; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("define void @muc_rt_release") != std::string::npos);
  CHECK(emitted.result.ir.find("define void @muc_rt_weak_release") != std::string::npos);
  CHECK(emitted.result.ir.find("underflow") != std::string::npos);
}

MU_TEST(codegen, array_reference_counts_are_atomic_unless_single_thread) {
  Emitted emitted("int main() { return 0; }\n");
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("atomicrmw add ptr") != std::string::npos);

  Emitted plain("int main() { return 0; }\n", muc::host_target(), {}, muc::OptLevel::O0,
                false, true);
  CHECK(plain.result.ok);
  if (!plain.result.ok) return;
  CHECK(plain.result.ir.find("atomic") == std::string::npos);
}

MU_TEST(codegen, shared_class_borrow_word_is_atomic_unless_single_thread) {
  const char* source =
      "shared class C {\n"
      "private:\n"
      "    int x;\n"
      "public:\n"
      "    C(int v) { x = v; }\n"
      "    int get() const { return x; }\n"
      "}\n"
      "int main() { C c = new C(3); const ref C r = c; return r.get() - 3; }\n";
  Emitted emitted(source);
  CHECK(!emitted.diag.has_errors());
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("borrow.acq") != std::string::npos);
  CHECK(emitted.result.ir.find("borrow.rel") != std::string::npos);
  CHECK(emitted.result.ir.find("atomicrmw add ptr") != std::string::npos);
  CHECK(emitted.result.ir.find("atomicrmw sub ptr") != std::string::npos);

  Emitted plain(source, muc::host_target(), {}, muc::OptLevel::O0, false, true);
  CHECK(plain.result.ok);
  if (!plain.result.ok) return;
  CHECK(plain.result.ir.find("borrow.acq") != std::string::npos);
  CHECK(plain.result.ir.find("atomic") == std::string::npos);
}

MU_TEST(codegen, empty_struct_lowers_zero_sized_values) {
  const std::string source =
      "struct Empty { }\n"
      "struct Holder { byte b; Empty e; int x; }\n"
      "class Only {\n"
      "    Empty e;\n"
      "}\n"
      "int main() {\n"
      "    Empty e = {};\n"
      "    Empty[4] a = [];\n"
      "    Holder h = {1, {}, 2};\n"
      "    Only c = new Only();\n"
      "    return (sizeof(Empty) as int) + (sizeof(Holder) as int) - 8 + h.x - 2\n"
      "         + (sizeof(a) as int) + (sizeof(c) as int) - 8;\n"
      "}\n";
  Emitted emitted(source);
  CHECK(!emitted.diag.has_errors());
  CHECK(emitted.result.ok);
  if (!emitted.result.ok) return;
  CHECK(emitted.result.ir.find("define i32 @main") != std::string::npos);
  CHECK(emitted.result.ir.find("{}") != std::string::npos);

  Emitted debug(source, muc::host_target(), {}, muc::OptLevel::O0, /*debug_info=*/true);
  CHECK(!debug.diag.has_errors());
  CHECK(debug.result.ok);
}
