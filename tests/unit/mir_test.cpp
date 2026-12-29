// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      unit tests for HIR→MIR lowering, verification, and printing
// not:       parsing, HIR typing, or codegen
// pass:      tests
// concept:   MIR

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "base/string_interner.hpp"
#include "config/target_info.hpp"
#include "diag/diagnostic_sink.hpp"
#include "hir/hir_builder.hpp"
#include "hir/hir_verify.hpp"
#include "mir/mir_lower.hpp"
#include "mir/mir_printer.hpp"
#include "mir/mir_verify.hpp"
#include "source/source_manager.hpp"
#include "syntax/ast/ast.hpp"
#include "syntax/lex/lexer.hpp"
#include "syntax/parse/parser.hpp"
#include "test_framework.hpp"
#include "types/type_table.hpp"

namespace {

struct LoweredMir {
  muc::SourceManager sources;
  muc::DiagnosticSink diag;
  muc::StringInterner interner;
  muc::TargetInfo target;
  muc::TypeTable types;
  muc::FileId file;
  muc::TokenStream tokens;
  muc::ast::Program program;
  muc::hir::HirUnit hir_unit;
  muc::mir::MirUnit unit;
  muc::MirVerifyOptions verify_options;

  explicit LoweredMir(std::string text, bool overflow_checks = true,
                      bool bounds_checks = true, bool null_checks = true)
      : target(muc::host_target()), types(target) {
    verify_options.bounds_checks = bounds_checks;
    verify_options.null_checks = null_checks;
    file = sources.add_file("test.mu", std::move(text));
    tokens = muc::Lexer(sources, file, diag).tokenize();
    muc::Parser parser(tokens, sources, interner, diag);
    program = parser.parse_program();
    muc::HirBuilder builder(program, sources, interner, types, diag);
    hir_unit = builder.build();
    muc::MirLowering lowering(hir_unit, types, interner, overflow_checks,
                              bounds_checks, null_checks);
    unit = lowering.lower();
  }

  [[nodiscard]] const muc::mir::MirFunction& function(std::size_t index = 0) const {
    return unit.functions.at(index);
  }

  [[nodiscard]] std::optional<std::string> verify() const {
    return muc::verify_mir(unit, types, nullptr, verify_options);
  }

  [[nodiscard]] std::optional<muc::MirVerifyFailure> verify_detailed() const {
    return muc::verify_mir_detailed(unit, types, nullptr, verify_options);
  }

  [[nodiscard]] std::string dump() const { return muc::print_mir(unit, types, interner); }
};

}  // namespace

MU_TEST(mir, lowers_minimal_main) {
  LoweredMir lowered("int main() { return 0; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK_EQ(lowered.unit.functions.size(), 1u);

  const muc::mir::MirFunction& main_fn = lowered.function();
  CHECK(main_fn.entry.valid());
  // Entry stack check: fail block + function-unwind block + the entry block.
  CHECK_EQ(main_fn.blocks.size(), 3u);
  const muc::mir::BasicBlock& entry = main_fn.blocks[0];
  // A constant return needs no temporaries: the only statement is the stack check.
  CHECK_EQ(entry.stmts.size(), 1u);
  CHECK(std::holds_alternative<muc::mir::StackCheckStmt>(entry.stmts[0].data));
  CHECK(entry.terminator.has_value());

  const auto* ret = std::get_if<muc::mir::ReturnTerminator>(&*entry.terminator);
  CHECK(ret != nullptr);
  if (ret != nullptr) {
    CHECK(ret->has_value);
    const auto* constant = std::get_if<muc::mir::IntConstant>(&ret->value.value);
    CHECK(constant != nullptr);
    if (constant != nullptr) CHECK_EQ(constant->value, 0u);
  }

  CHECK(!lowered.verify().has_value());
  const std::string dump = lowered.dump();
  CHECK(dump.find("fn main() -> int") != std::string::npos);
  CHECK(dump.find("bb0:") != std::string::npos);
  CHECK(dump.find("return") != std::string::npos);
}

MU_TEST(mir, lowers_local_declaration) {
  LoweredMir lowered("int f() { int x = 1; return x; }\n");
  CHECK(!lowered.diag.has_errors());
  const muc::mir::MirFunction& function = lowered.function();
  // One named local plus the pending-unwind fallback temporary.
  CHECK_EQ(function.locals.size(), 2u);
  CHECK_EQ(function.locals[0].name.valid(), true);

  const muc::mir::BasicBlock& entry = function.blocks[0];
  CHECK_EQ(entry.stmts.size(), 2u);  // stack check, then the local declaration
  CHECK(std::holds_alternative<muc::mir::StackCheckStmt>(entry.stmts[0].data));
  CHECK(std::holds_alternative<muc::mir::AssignStmt>(entry.stmts[1].data));
  CHECK(!lowered.verify().has_value());
}

MU_TEST(mir, lowers_conditional_to_a_cfg) {
  LoweredMir lowered("int f(bool c) { return if c { 1 } else { 2 }; }\n");
  CHECK(!lowered.diag.has_errors());
  const muc::mir::MirFunction& function = lowered.function();
  CHECK_EQ(function.blocks.size(), 6u);  // entry, then, else, join + stack-check fail/unwind

  const auto* branch =
      std::get_if<muc::mir::BranchTerminator>(&*function.blocks[function.entry.value()].terminator);
  CHECK(branch != nullptr);
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("branch") != std::string::npos);
}

MU_TEST(mir, lowers_short_circuit_logic) {
  LoweredMir lowered("bool f(bool a, bool b) { return a and b; }\n");
  CHECK(!lowered.diag.has_errors());
  const muc::mir::MirFunction& function = lowered.function();
  CHECK_EQ(function.blocks.size(), 6u);  // entry, short, rhs, join + stack-check fail/unwind
  CHECK(!lowered.verify().has_value());
}

MU_TEST(mir, lowers_calls_with_a_destination) {
  LoweredMir lowered("int g(int a) { return a; }\nint f() { return g(1); }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK_EQ(lowered.unit.functions.size(), 2u);

  const muc::mir::MirFunction& f = lowered.function(1);
  const muc::mir::BasicBlock& entry = f.blocks[0];
  const muc::mir::CallStmt* call = nullptr;
  for (const auto& statement : entry.stmts) {
    if (const auto* candidate = std::get_if<muc::mir::CallStmt>(&statement.data)) {
      call = candidate;
      break;
    }
  }
  CHECK(call != nullptr);
  if (call != nullptr) {
    CHECK(call->has_destination);
    CHECK_EQ(call->args.size(), 1u);
    CHECK_EQ(call->callee.value(), 0u);
  }
  CHECK(!lowered.verify().has_value());
}

MU_TEST(mir, lowers_widening_as_a_cast) {
  LoweredMir lowered("long f(int x) { return x; }\n");
  CHECK(!lowered.diag.has_errors());
  const muc::mir::BasicBlock& entry = lowered.function().blocks[0];
  const muc::mir::AssignStmt* assign = nullptr;
  for (const auto& statement : entry.stmts) {
    if (const auto* candidate = std::get_if<muc::mir::AssignStmt>(&statement.data)) {
      assign = candidate;
      break;
    }
  }
  CHECK(assign != nullptr);
  if (assign != nullptr) {
    const auto* cast = std::get_if<muc::mir::CastRvalue>(&assign->rvalue);
    CHECK(cast != nullptr);
    if (cast != nullptr) {
      CHECK(cast->to == lowered.types.long_type());
      CHECK(lowered.types.info(cast->operand.type).bits == 32u);
    }
  }
  CHECK(!lowered.verify().has_value());
  CHECK(lowered.dump().find("as long") != std::string::npos);
}

MU_TEST(mir, explicit_casts_are_marked) {
  LoweredMir lowered("int f(long x) { return x as int; }\n");
  CHECK(!lowered.diag.has_errors());
  const muc::mir::AssignStmt* assign = nullptr;
  for (const auto& statement : lowered.function().blocks[0].stmts) {
    if (const auto* candidate = std::get_if<muc::mir::AssignStmt>(&statement.data)) {
      assign = candidate;
      break;
    }
  }
  CHECK(assign != nullptr);
  if (assign != nullptr) {
    const auto* cast = std::get_if<muc::mir::CastRvalue>(&assign->rvalue);
    CHECK(cast != nullptr);
    if (cast != nullptr) CHECK(cast->explicit_cast);
  }
  CHECK(!lowered.verify().has_value());
}

MU_TEST(mir, void_call_has_no_destination) {
  LoweredMir lowered("void g() { }\nvoid f() { g(); }\n");
  CHECK(!lowered.diag.has_errors());
  const muc::mir::MirFunction& f = lowered.function(1);
  const muc::mir::CallStmt* call = nullptr;
  for (const auto& statement : f.blocks[0].stmts) {
    if (const auto* candidate = std::get_if<muc::mir::CallStmt>(&statement.data)) {
      call = candidate;
      break;
    }
  }
  CHECK(call != nullptr);
  if (call != nullptr) CHECK(!call->has_destination);
  CHECK(!lowered.verify().has_value());
}

MU_TEST(mir, declaration_functions_have_no_blocks) {
  LoweredMir lowered("extern int g(int a);\n");
  CHECK(!lowered.diag.has_errors());
  const muc::mir::MirFunction& g = lowered.function();
  CHECK(!g.entry.valid());
  CHECK(g.blocks.empty());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(mir, lowers_if_and_while_to_a_cfg) {
  LoweredMir lowered(
      "int f(bool c, int n) {\n"
      "    int x = 0;\n"
      "    if (c) { x = 1; } else { x = 2; }\n"
      "    while (x < n) { x = x + 1; }\n"
      "    return x;\n"
      "}\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  std::size_t branches = 0;
  std::size_t gotos = 0;
  for (const muc::mir::BasicBlock& block : lowered.function().blocks) {
    if (!block.terminator) continue;
    if (std::holds_alternative<muc::mir::BranchTerminator>(*block.terminator)) ++branches;
    if (std::holds_alternative<muc::mir::GotoTerminator>(*block.terminator)) ++gotos;
  }
  CHECK(branches >= 2u);  // the if and the loop header
  CHECK(gotos >= 2u);     // branch joins plus the loop back edge
}

MU_TEST(mir, lowers_for_with_break_and_continue) {
  LoweredMir lowered(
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

  // The loop must have a step block that continue reaches: at least two incoming gotos
  // (from the body end and from the conditional continue).
  std::size_t gotos = 0;
  for (const muc::mir::BasicBlock& block : lowered.function().blocks) {
    if (block.terminator && std::holds_alternative<muc::mir::GotoTerminator>(*block.terminator)) {
      ++gotos;
    }
  }
  CHECK(gotos >= 4u);
}

MU_TEST(mir, lowers_array_access_with_bounds_checks) {
  LoweredMir lowered("int f() { int[3] a = [1, 2, 3]; return a[1]; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  std::size_t checks = 0;
  std::size_t projected = 0;
  for (const muc::mir::BasicBlock& block : lowered.function().blocks) {
    for (const muc::mir::Stmt& statement : block.stmts) {
      if (std::holds_alternative<muc::mir::CheckBoundsStmt>(statement.data)) ++checks;
      if (const auto* assign = std::get_if<muc::mir::AssignStmt>(&statement.data)) {
        if (!assign->place.projections.empty()) ++projected;
      }
    }
  }
  CHECK_EQ(checks, 1u);
  CHECK_EQ(projected, 3u);  // the three literal stores; the read is a return operand

  const auto* ret = std::get_if<muc::mir::ReturnTerminator>(
      &*lowered.function().blocks[0].terminator);
  CHECK(ret != nullptr);
  if (ret != nullptr) {
    const auto* place = std::get_if<muc::mir::Place>(&ret->value.value);
    CHECK(place != nullptr);
    if (place != nullptr) CHECK_EQ(place->projections.size(), 1u);
  }
}

MU_TEST(mir, lowers_address_deref_and_null_check) {
  LoweredMir lowered(
      "int f() { int x = 7; int* p = &x; // SAFETY: x is alive here\n"
      " unsafe { return *p; } }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  bool saw_address = false;
  bool saw_null_check = false;
  for (const muc::mir::BasicBlock& block : lowered.function().blocks) {
    for (const muc::mir::Stmt& statement : block.stmts) {
      if (const auto* assign = std::get_if<muc::mir::AssignStmt>(&statement.data)) {
        if (std::holds_alternative<muc::mir::AddressRvalue>(assign->rvalue)) saw_address = true;
      }
      if (std::holds_alternative<muc::mir::CheckNullStmt>(statement.data)) saw_null_check = true;
    }
  }
  CHECK(saw_address);
  CHECK(saw_null_check);
}

MU_TEST(mir, lowers_struct_fields_to_field_projections) {
  LoweredMir lowered(
      "struct Point { int x, y; }\n"
      "int f() { Point p = {1}; p.y = 2; return p.x + p.y; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  std::size_t field_stores = 0;
  for (const muc::mir::BasicBlock& block : lowered.function().blocks) {
    for (const muc::mir::Stmt& statement : block.stmts) {
      if (const auto* assign = std::get_if<muc::mir::AssignStmt>(&statement.data)) {
        for (const muc::mir::Projection& projection : assign->place.projections) {
          if (projection.kind == muc::mir::Projection::Kind::Field) ++field_stores;
        }
      }
    }
  }
  CHECK(field_stores >= 3u);  // two literal fields plus the p.y assignment
}

MU_TEST(mir, lowers_match_to_a_cfg) {
  LoweredMir lowered(
      "enum Color { Red, Green, Blue }\n"
      "int f(Color c) { match c { Color.Red: { return 1; } Color.Green: { return 2; } "
      "Color.Blue: { return 3; } } }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  std::size_t branches = 0;
  for (const muc::mir::BasicBlock& block : lowered.function().blocks) {
    if (block.terminator &&
        std::holds_alternative<muc::mir::BranchTerminator>(*block.terminator)) {
      ++branches;
    }
  }
  CHECK(branches >= 3u);
}

MU_TEST(mir, lowers_variant_match_to_tag_branches) {
  LoweredMir lowered(
      "variant V { A; B int; }\n"
      "int f(V v) { match v { V.A: { return 1; } V.B(x): { return x + 1; } } }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  const std::string dump = lowered.dump();
  std::size_t tag_projections = 0;
  for (std::size_t at = dump.find("#tag"); at != std::string::npos;
       at = dump.find("#tag", at + 1)) {
    ++tag_projections;
  }
  CHECK(tag_projections >= 2u);
  CHECK(dump.find("#payload[1,0]") != std::string::npos);
}

MU_TEST(mir, lowers_dynamic_interface_dispatch) {
  LoweredMir lowered(
      "interface Shape { int area() const; }\n"
      "class R : Shape { int v; R(int x) { v = x; } int area() const { return v; } }\n"
      "int apply(dynamic Shape s) { return s.area(); }\n"
      "int main() { R r = new R(7); return apply(r) - 7; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  const std::string dump = lowered.dump();
  CHECK(dump.find("dynamic") != std::string::npos);
  CHECK(dump.find("dcall") != std::string::npos);
}

MU_TEST(mir, lowers_entry_stack_check_with_stack_overflow_raise) {
  LoweredMir lowered("int f() { return 1; }\n");
  CHECK(!lowered.diag.has_errors());
  const muc::mir::MirFunction& function = lowered.function();
  const muc::mir::BasicBlock& entry = function.blocks[0];
  CHECK(!entry.stmts.empty());
  if (entry.stmts.empty()) return;
  const auto* check = std::get_if<muc::mir::StackCheckStmt>(&entry.stmts[0].data);
  CHECK(check != nullptr);
  if (check == nullptr) return;
  CHECK(check->fail.valid());
  const muc::mir::BasicBlock& fail = function.blocks[check->fail.value()];
  CHECK(!fail.stmts.empty());
  if (fail.stmts.empty()) return;
  const auto* raised = std::get_if<muc::mir::RaiseExceptionStmt>(&fail.stmts[0].data);
  CHECK(raised != nullptr);
  if (raised != nullptr) {
    CHECK(raised->tag == lowered.types.stack_overflow_exception_type());
  }
}

MU_TEST(mir, lowers_safety_checks_to_raises) {
  LoweredMir lowered(
      "int main() { int[2] a = [1, 2]; try { return a[5]; } "
      "catch (IndexException e) { return 3; } }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  std::size_t raises = 0;
  for (const muc::mir::MirFunction& function : lowered.unit.functions) {
    for (const muc::mir::BasicBlock& block : function.blocks) {
      for (const muc::mir::Stmt& statement : block.stmts) {
        if (std::holds_alternative<muc::mir::RaiseExceptionStmt>(statement.data)) {
          ++raises;
        }
      }
    }
  }
  // One raise for the bounds check, one for the entry stack-overflow check.
  CHECK_EQ(raises, 2u);
  CHECK(lowered.dump().find("raise") != std::string::npos);
}

MU_TEST(mir, lowers_exceptions_to_pending_checks) {
  LoweredMir lowered(
      "const class E : Exception { private int v; E(int x) { v = x; } int get() const { return v; } }\n"
      "int f(int x) { try { throw new E(x); } catch (E e) { return e.get(); } }\n"
      "int main() { return f(-2); }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  const std::string dump = lowered.dump();
  CHECK(dump.find("exc_pending") != std::string::npos);
  CHECK(dump.find("catch E") != std::string::npos);
  CHECK(dump.find("throw") != std::string::npos);
}

MU_TEST(mir, reference_counts_dynamic_interface_values) {
  LoweredMir lowered(
      "interface I { int get() const; }\n"
      "const class C : I, Exception { private int v; C(int x) { v = x; } int get() const { return v; } }\n"
      "int helper() { C c = new C(1); dynamic I d = c; return d.get(); }\n"
      "int main() { return helper(); }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  const std::string dump = lowered.dump();
  CHECK(dump.find("retain") != std::string::npos);
  CHECK(dump.find("release") != std::string::npos);
}

MU_TEST(mir, lowers_dynamic_is_and_as) {
  LoweredMir lowered(
      "interface I { int get() const; }\n"
      "const class A : I, Exception { private int v; A(int x) { v = x; } int get() const { return v; } }\n"
      "int main() { A a = new A(5); dynamic I d = a; A e = d as A; "
      "return if d is A { 1 } else { 0 }; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  const std::string dump = lowered.dump();
  CHECK(dump.find("= is ") != std::string::npos);
  CHECK(dump.find("= as ") != std::string::npos);
}

MU_TEST(mir, lowers_class_construction_to_allocation) {
  LoweredMir lowered(
      "class C { int x; C(int v) { x = v; } int get() const { return x; } }\n"
      "int f() { C c = new C(5); return c.get(); }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  std::size_t allocations = 0;
  for (const muc::mir::BasicBlock& block : lowered.function().blocks) {
    for (const muc::mir::Stmt& statement : block.stmts) {
      if (std::holds_alternative<muc::mir::AllocateStmt>(statement.data)) ++allocations;
    }
  }
  CHECK_EQ(allocations, 1u);
  CHECK(lowered.dump().find("alloc") != std::string::npos);
}

MU_TEST(mir, inserts_class_reference_counting) {
  LoweredMir lowered(
      "class C { int x; C(int v) { x = v; } }\n"
      "C make() { return new C(1); }\n"
      "int f() { C a = new C(1); C b = a; b = new C(2); C c = make(); return 0; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  std::size_t retains = 0;
  std::size_t releases = 0;
  for (const muc::mir::MirFunction& function : lowered.unit.functions) {
    for (const muc::mir::BasicBlock& block : function.blocks) {
      for (const muc::mir::Stmt& statement : block.stmts) {
        if (std::holds_alternative<muc::mir::RetainStmt>(statement.data)) ++retains;
        if (std::holds_alternative<muc::mir::ReleaseStmt>(statement.data)) ++releases;
      }
    }
  }
  CHECK(retains >= 4u);
  CHECK(releases >= 4u);
  const std::string dump = lowered.dump();
  CHECK(dump.find("retain") != std::string::npos);
  CHECK(dump.find("release") != std::string::npos);
}

MU_TEST(mir, lowers_method_calls_with_a_receiver_address) {
  LoweredMir lowered(
      "struct Point { int x, y; int sum() const { return x + y; } }\n"
      "int f() { Point p = {1, 2}; return p.sum(); }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  bool saw_receiver_address = false;
  for (const muc::mir::BasicBlock& block : lowered.function(0).blocks) {
    for (const muc::mir::Stmt& statement : block.stmts) {
      const auto* call = std::get_if<muc::mir::CallStmt>(&statement.data);
      if (call == nullptr) continue;
      if (!call->args.empty() && std::holds_alternative<muc::mir::Place>(call->args[0].value)) {
        saw_receiver_address = true;
      }
    }
  }
  CHECK(saw_receiver_address);
}

MU_TEST(mir, lowers_constructor_calls_with_a_this_pointer) {
  LoweredMir lowered(
      "struct Point { int x, y; Point(int a, int b) { x = a; y = b; } }\n"
      "int f() { Point p = Point(4, 5); return p.x; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  bool saw_address = false;
  for (const muc::mir::BasicBlock& block : lowered.function(0).blocks) {
    for (const muc::mir::Stmt& statement : block.stmts) {
      const auto* assign = std::get_if<muc::mir::AssignStmt>(&statement.data);
      if (assign != nullptr && std::holds_alternative<muc::mir::AddressRvalue>(assign->rvalue)) {
        saw_address = true;
      }
    }
  }
  CHECK(saw_address);
}

MU_TEST(mir, lowers_for_in_to_a_cfg) {
  LoweredMir lowered(
      "int f() { int[3] a = [1, 2, 3]; int s = 0; for v in a { s = s + v; } return s; }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  std::size_t branches = 0;
  std::size_t gotos = 0;
  for (const muc::mir::BasicBlock& block : lowered.function().blocks) {
    if (!block.terminator) continue;
    if (std::holds_alternative<muc::mir::BranchTerminator>(*block.terminator)) ++branches;
    if (std::holds_alternative<muc::mir::GotoTerminator>(*block.terminator)) ++gotos;
  }
  CHECK(branches >= 1u);
  CHECK(gotos >= 2u);
}

MU_TEST(mir, lowers_pointer_projection_and_null_checks) {
  LoweredMir lowered(
      "struct P { int x, y; int sum() const { return x + y; } }\n"
      "int f() { P p = {3, 4}; P* q = &p; // SAFETY: q points at p\n"
      " unsafe { q->x = q->x + 1; return q->sum() + q[0].y; } }\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  const std::string dump = lowered.dump();
  CHECK(dump.find("check_null") != std::string::npos);
  CHECK(dump.find("q[") != std::string::npos);
  CHECK(dump.find("q.*") != std::string::npos);
}

MU_TEST(mir, verifier_rejects_a_partially_initialized_local) {
  LoweredMir lowered("int f(bool c) { int x = 0; if (c) { x = 1; } return x; }\n");
  CHECK(!lowered.verify().has_value());

  // Drop the initialization; only the `if` branch assigns x now. The entry block starts
  // with the stack check, so remove the AssignStmt specifically.
  auto& entry = lowered.unit.functions[0].blocks[0];
  for (auto it = entry.stmts.begin(); it != entry.stmts.end(); ++it) {
    if (std::holds_alternative<muc::mir::AssignStmt>(it->data)) {
      entry.stmts.erase(it);
      break;
    }
  }
  CHECK(lowered.verify().has_value());
}

MU_TEST(mir, verifier_rejects_use_before_initialization) {
  LoweredMir lowered("int f() { int x = 1; return x; }\n");
  CHECK(!lowered.verify().has_value());

  // Drop the initializing assignment; the return now reads an uninitialized local.
  lowered.unit.functions[0].blocks[0].stmts.clear();
  CHECK(lowered.verify().has_value());
}

MU_TEST(mir, verifier_rejects_invalid_branch_targets) {
  LoweredMir lowered("int f(bool c) { return if c { 1 } else { 2 }; }\n");
  CHECK(!lowered.verify().has_value());

  auto& entry = lowered.unit.functions[0].blocks[0];
  auto* branch = std::get_if<muc::mir::BranchTerminator>(&*entry.terminator);
  CHECK(branch != nullptr);
  if (branch != nullptr) branch->then_block = muc::BlockId{99};
  CHECK(lowered.verify().has_value());
}

MU_TEST(mir, verifier_rejects_a_missing_terminator) {
  LoweredMir lowered("int main() { return 0; }\n");
  lowered.unit.functions[0].blocks[0].terminator.reset();
  CHECK(lowered.verify().has_value());
}

MU_TEST(mir, verifier_rejects_out_of_range_callee_parameter_before_indexing) {
  LoweredMir lowered("int main() { return target(1); }\n"
                     "int target(int value) { return value; }\n");
  CHECK_EQ(lowered.unit.functions.size(), 2u);
  if (lowered.unit.functions.size() != 2u) return;
  lowered.unit.functions[1].params[0] = muc::MirLocalId{0xFFFFFFFFu};
  const auto error = lowered.verify();
  CHECK(error.has_value());
  if (error.has_value()) CHECK(error->find("callee parameter id out of range") != std::string::npos);
}

MU_TEST(mir, verifier_rejects_invalid_capturing_delegate_environment_type) {
  LoweredMir lowered("int main() { return 0; }\n");
  auto& function = lowered.unit.functions[0];
  const muc::TypeId delegate =
      lowered.types.delegate_type({}, lowered.types.int_type(), false, false);
  const muc::MirLocalId destination{static_cast<std::uint32_t>(function.locals.size())};
  muc::mir::MirLocal local;
  local.type = delegate;
  function.locals.push_back(local);
  function.blocks[function.entry.value()].stmts.push_back(
      muc::mir::Stmt{function.blocks[function.entry.value()].span,
                     muc::mir::MakeCapturingDelegateStmt{
                         muc::FuncId{0}, muc::TypeId{0xFFFFFFFFu}, {}, destination}});
  const auto error = lowered.verify();
  CHECK(error.has_value());
  if (error.has_value()) CHECK(error->find("env is not a valid struct") != std::string::npos);
}

MU_TEST(mir, verifier_rejects_capturing_delegate_field_count_mismatch_safely) {
  LoweredMir lowered("int main() { return 0; }\n");
  auto& function = lowered.unit.functions[0];
  const muc::TypeId delegate =
      lowered.types.delegate_type({}, lowered.types.int_type(), false, false);
  const muc::TypeId environment = lowered.types.struct_type("EmptyEnv", {});
  const muc::MirLocalId destination{static_cast<std::uint32_t>(function.locals.size())};
  muc::mir::MirLocal local;
  local.type = delegate;
  function.locals.push_back(local);
  function.blocks[function.entry.value()].stmts.push_back(
      muc::mir::Stmt{function.blocks[function.entry.value()].span,
                     muc::mir::MakeCapturingDelegateStmt{
                         muc::FuncId{0}, environment, {}, destination}});
  const auto error = lowered.verify();
  CHECK(error.has_value());
  if (error.has_value()) CHECK(error->find("capture count mismatch") != std::string::npos);
}


MU_TEST(mir, verifier_rejects_double_borrow_acquire) {
  LoweredMir lowered(
      "class C {\n"
      "    int v;\n"
      "    C() { v = 0; }\n"
      "    int length() const { return 2; }\n"
      "    ref int operator[](isize i) { return v; }\n"
      "}\n"
      "int main() {\n"
      "    C a = new C();\n"
      "    for ref v in a { v = 1; }\n"
      "    return 0;\n"
      "}\n");
  CHECK(!lowered.diag.has_errors());
  bool found = false;
  for (auto& function : lowered.unit.functions) {
    for (auto& block : function.blocks) {
      for (std::size_t i = 0; i < block.stmts.size(); ++i) {
        if (!std::holds_alternative<muc::mir::BorrowAcquireStmt>(
                block.stmts[i].data)) {
          continue;
        }
        block.stmts.insert(block.stmts.begin() + static_cast<std::ptrdiff_t>(i + 1),
                           block.stmts[i]);
        found = true;
        break;
      }
      if (found) break;
    }
    if (found) break;
  }
  CHECK(found);
  const auto error = lowered.verify();
  CHECK(error.has_value());
  if (error.has_value()) CHECK(error->find("acquired twice") != std::string::npos);
}

MU_TEST(mir, verifier_rejects_unreleased_borrow_guard) {
  LoweredMir lowered(
      "class C {\n"
      "    int v;\n"
      "    C() { v = 0; }\n"
      "    int length() const { return 2; }\n"
      "    ref int operator[](isize i) { return v; }\n"
      "}\n"
      "int main() {\n"
      "    C a = new C();\n"
      "    for ref v in a { v = 1; }\n"
      "    return 0;\n"
      "}\n");
  CHECK(!lowered.diag.has_errors());
  bool found = false;
  for (auto& function : lowered.unit.functions) {
    for (auto& block : function.blocks) {
      const auto before = block.stmts.size();
      block.stmts.erase(
          std::remove_if(block.stmts.begin(), block.stmts.end(),
                         [](const muc::mir::Stmt& statement) {
                           return std::holds_alternative<
                               muc::mir::BorrowReleaseStmt>(statement.data);
                         }),
          block.stmts.end());
      found = found || block.stmts.size() != before;
    }
  }
  CHECK(found);
  const auto error = lowered.verify();
  CHECK(error.has_value());
  if (error.has_value()) {
    CHECK(error->find("not released before return") != std::string::npos);
  }
}

MU_TEST(mir, verifier_rejects_tag_check_alternative_out_of_range) {
  LoweredMir lowered(
      "variant V { A int; B int; }\n"
      "int f(V v) {\n"
      "    return match v { V.A(ref x): x; V.B(y): y; };\n"
      "}\n"
      "int main() { V v = V.A(1); return f(v) - 1; }\n");
  CHECK(!lowered.diag.has_errors());
  bool found = false;
  for (auto& function : lowered.unit.functions) {
    for (auto& block : function.blocks) {
      for (auto& statement : block.stmts) {
        if (auto* check = std::get_if<muc::mir::TagCheckStmt>(&statement.data)) {
          check->alternative = 999;
          found = true;
        }
      }
    }
  }
  CHECK(found);
  const auto error = lowered.verify();
  CHECK(error.has_value());
  if (error.has_value()) {
    CHECK(error->find("tag check: alternative out of range") != std::string::npos);
  }
}

MU_TEST(mir, verifier_rejects_variant_tag_constant_out_of_range) {
  LoweredMir lowered(
      "variant V { A int; B int; }\n"
      "int main() { V v = V.A(1); return 0; }\n");
  CHECK(!lowered.diag.has_errors());
  bool found = false;
  for (auto& function : lowered.unit.functions) {
    for (auto& block : function.blocks) {
      for (auto& statement : block.stmts) {
        auto* assign = std::get_if<muc::mir::AssignStmt>(&statement.data);
        if (assign == nullptr) continue;
        bool tag_place = false;
        for (const auto& projection : assign->place.projections) {
          if (projection.kind == muc::mir::Projection::Kind::VariantTag) {
            tag_place = true;
            break;
          }
        }
        if (!tag_place) continue;
        auto* operand = std::get_if<muc::mir::Operand>(&assign->rvalue);
        if (operand == nullptr) continue;
        auto* constant = std::get_if<muc::mir::IntConstant>(&operand->value);
        if (constant == nullptr) continue;
        constant->value = 999;
        found = true;
      }
    }
  }
  CHECK(found);
  const auto error = lowered.verify();
  CHECK(error.has_value());
  if (error.has_value()) {
    CHECK(error->find("assign: variant tag out of range") != std::string::npos);
  }
}


MU_TEST(mir, verifier_rejects_dynamic_call_interface_mismatch) {
  LoweredMir lowered(
      "interface I { int f(); }\n"
      "class C : I { int f() { return 1; } }\n"
      "int main() { C c = new C(); I i = c; return i.f() - 1; }\n");
  CHECK(!lowered.diag.has_errors());
  bool found = false;
  for (auto& function : lowered.unit.functions) {
    for (auto& block : function.blocks) {
      for (auto& statement : block.stmts) {
        if (auto* call = std::get_if<muc::mir::DynamicCallStmt>(&statement.data)) {
          call->interface_type = lowered.types.int_type();
          found = true;
        }
      }
    }
  }
  CHECK(found);
  const auto error = lowered.verify();
  CHECK(error.has_value());
  if (error.has_value()) {
    CHECK(error->find("dynamic call: receiver is not the matching interface") !=
          std::string::npos);
  }
}


MU_TEST(mir, bounds_policy_controls_check_insertion) {
  const char* source =
      "int main() {\n"
      "    int[2] a = [];\n"
      "    return a[1];\n"
      "}\n";
  LoweredMir with_checks(source);
  LoweredMir without_checks(source, true, false, true);
  CHECK(!with_checks.diag.has_errors());
  CHECK(!without_checks.diag.has_errors());
  const auto count_bounds = [](const LoweredMir& lowered) {
    std::size_t count = 0;
    for (const auto& function : lowered.unit.functions) {
      for (const auto& block : function.blocks) {
        for (const auto& statement : block.stmts) {
          if (std::holds_alternative<muc::mir::CheckBoundsStmt>(statement.data)) {
            ++count;
          }
        }
      }
    }
    return count;
  };
  CHECK(count_bounds(with_checks) > count_bounds(without_checks));
}

MU_TEST(mir, null_policy_controls_check_insertion) {
  const char* source =
      "int read(int* p) {\n"
      "    // SAFETY: the caller guarantees p is a valid pointer.\n"
      "    unsafe { return *p; }\n"
      "}\n"
      "int main() { return 0; }\n";
  LoweredMir with_checks(source);
  LoweredMir without_checks(source, true, true, false);
  CHECK(!with_checks.diag.has_errors());
  CHECK(!without_checks.diag.has_errors());
  const auto count_nulls = [](const LoweredMir& lowered) {
    std::size_t count = 0;
    for (const auto& function : lowered.unit.functions) {
      for (const auto& block : function.blocks) {
        for (const auto& statement : block.stmts) {
          if (std::holds_alternative<muc::mir::CheckNullStmt>(statement.data)) {
            ++count;
          }
        }
      }
    }
    return count;
  };
  CHECK(count_nulls(with_checks) > count_nulls(without_checks));
}

MU_TEST(mir, verifier_requires_a_dominating_bounds_check) {
  LoweredMir lowered("int f(int i) { int[3] a = [1, 2, 3]; return a[i]; }\n");
  CHECK(!lowered.diag.has_errors());
  bool removed = false;
  for (auto& block : lowered.unit.functions[0].blocks) {
    for (auto it = block.stmts.begin(); it != block.stmts.end(); ++it) {
      if (std::holds_alternative<muc::mir::CheckBoundsStmt>(it->data)) {
        block.stmts.erase(it);
        removed = true;
        break;
      }
    }
    if (removed) break;
  }
  CHECK(removed);
  const auto error = lowered.verify();
  CHECK(error.has_value());
  if (error.has_value()) CHECK(error->find("bounds check") != std::string::npos);
}

MU_TEST(mir, verifier_requires_a_dominating_null_check) {
  LoweredMir lowered(
      "class C { public int x; }\n"
      "int f() { C c = new C(); return c.x; }\n");
  CHECK(!lowered.diag.has_errors());
  std::size_t removed = 0;
  for (auto& block : lowered.unit.functions[0].blocks) {
    for (auto it = block.stmts.begin(); it != block.stmts.end();) {
      if (std::holds_alternative<muc::mir::CheckNullStmt>(it->data)) {
        it = block.stmts.erase(it);
        ++removed;
      } else {
        ++it;
      }
    }
  }
  CHECK(removed > 0u);
  const auto error = lowered.verify();
  CHECK(error.has_value());
  if (error.has_value()) CHECK(error->find("null check") != std::string::npos);
}

MU_TEST(mir, verifier_exempts_unsafe_terminators_from_check_requirements) {
  LoweredMir lowered(
      "class C { public int x; }\n"
      "int f() { C c = new C(); return c.x; }\n");
  CHECK(!lowered.diag.has_errors());
  for (auto& block : lowered.unit.functions[0].blocks) {
    for (auto it = block.stmts.begin(); it != block.stmts.end();) {
      if (std::holds_alternative<muc::mir::CheckNullStmt>(it->data)) {
        it = block.stmts.erase(it);
      } else {
        ++it;
      }
    }
    for (auto& statement : block.stmts) statement.unsafe = true;
    if (block.terminator.has_value()) {
      if (auto* ret = std::get_if<muc::mir::ReturnTerminator>(&*block.terminator)) {
        ret->unsafe = true;
      }
    }
  }
  CHECK(!lowered.verify().has_value());
}

MU_TEST(mir, verifier_requires_the_bounds_check_to_guard_the_same_array) {
  LoweredMir lowered("int f() { int[3] a = [1, 2, 3]; return a[1]; }\n");
  CHECK(!lowered.diag.has_errors());
  bool changed = false;
  for (auto& block : lowered.unit.functions[0].blocks) {
    for (auto& statement : block.stmts) {
      if (auto* check = std::get_if<muc::mir::CheckBoundsStmt>(&statement.data)) {
        check->length = 2;
        changed = true;
        break;
      }
    }
    if (changed) break;
  }
  CHECK(changed);
  const auto error = lowered.verify();
  CHECK(error.has_value());
  if (error.has_value()) {
    CHECK(error->find("does not match the guarded array") != std::string::npos);
  }
}

MU_TEST(mir, verifier_requires_failure_blocks_to_raise_the_expected_error) {
  LoweredMir lowered("int f() { int[3] a = [1, 2, 3]; return a[1]; }\n");
  CHECK(!lowered.diag.has_errors());
  bool changed = false;
  for (auto& block : lowered.unit.functions[0].blocks) {
    for (auto& statement : block.stmts) {
      if (auto* check = std::get_if<muc::mir::CheckBoundsStmt>(&statement.data)) {
        check->fail = muc::BlockId{0};
        changed = true;
        break;
      }
    }
    if (changed) break;
  }
  CHECK(changed);
  const auto error = lowered.verify();
  CHECK(error.has_value());
  if (error.has_value()) {
    CHECK(error->find("fail block does not raise") != std::string::npos);
  }
}

MU_TEST(mir, verifier_rejects_an_uninitialized_index_in_a_destination_place) {
  LoweredMir lowered("int f() { int[3] a = [1, 2, 3]; return 0; }\n");
  CHECK(!lowered.diag.has_errors());
  std::uint32_t index_local = ~0u;
  for (const auto& block : lowered.unit.functions[0].blocks) {
    for (const auto& statement : block.stmts) {
      if (const auto* assign = std::get_if<muc::mir::AssignStmt>(&statement.data)) {
        if (!assign->place.projections.empty() &&
            assign->place.projections.front().kind == muc::mir::Projection::Kind::Index &&
            assign->place.projections.front().index.valid()) {
          index_local = assign->place.projections.front().index.value();
        }
      }
    }
  }
  CHECK(index_local != ~0u);
  bool removed = false;
  for (auto& block : lowered.unit.functions[0].blocks) {
    for (auto it = block.stmts.begin(); it != block.stmts.end();) {
      const auto* assign = std::get_if<muc::mir::AssignStmt>(&it->data);
      if (assign != nullptr && assign->place.projections.empty() &&
          assign->place.local.valid() && assign->place.local.value() == index_local) {
        it = block.stmts.erase(it);
        removed = true;
      } else {
        ++it;
      }
    }
  }
  CHECK(removed);
  const auto error = lowered.verify();
  CHECK(error.has_value());
  if (error.has_value()) CHECK(error->find("uninitialized") != std::string::npos);
}

MU_TEST(mir, verifier_accepts_disabled_bounds_and_null_checks) {
  LoweredMir no_bounds("int f() { int[] a = new int[2]; return a[0]; }\n", true, false,
                       true);
  CHECK(!no_bounds.diag.has_errors());
  CHECK(!no_bounds.verify().has_value());

  LoweredMir no_null(
      "class C { public int x; }\n"
      "int f() { C c = new C(); return c.x; }\n",
      true, true, false);
  CHECK(!no_null.diag.has_errors());
  CHECK(!no_null.verify().has_value());
}

namespace {
constexpr char kMemPrelude[] = R"(
extern void* memcpy(void* destination, void* source, usize count);
extern void* memmove(void* destination, void* source, usize count);
struct Buf { byte[8] data; }
)";
}

MU_TEST(mir, verifier_accepts_memcpy_within_the_destination) {
  LoweredMir lowered(std::string(kMemPrelude) +
                     "int f(byte[8]* src) {\n"
                     "    Buf b = {};\n"
                     "    // SAFETY: the copy fits the destination and the source.\n"
                     "    unsafe { memcpy((&b.data) as void*, src as void*, 8); }\n"
                     "    return 0;\n"
                     "}\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
}

MU_TEST(mir, verifier_rejects_memcpy_past_the_destination) {
  LoweredMir lowered(std::string(kMemPrelude) +
                     "int f(byte[8]* src) {\n"
                     "    Buf b = {};\n"
                     "    // SAFETY: test.\n"
                     "    unsafe { memcpy((&b.data) as void*, src as void*, 12); }\n"
                     "    return 0;\n"
                     "}\n");
  CHECK(!lowered.diag.has_errors());
  const auto error = lowered.verify();
  CHECK(error.has_value());
  if (error.has_value()) CHECK(error->find("exceeds the object's size") != std::string::npos);
}

MU_TEST(mir, mem_violations_are_user_failures_with_a_span) {
  LoweredMir lowered(std::string(kMemPrelude) +
                     "int f(byte[8]* src) {\n"
                     "    Buf b = {};\n"
                     "    // SAFETY: test.\n"
                     "    unsafe { memcpy((&b.data) as void*, src as void*, 12); }\n"
                     "    return 0;\n"
                     "}\n");
  CHECK(!lowered.diag.has_errors());
  const auto failure = lowered.verify_detailed();
  CHECK(failure.has_value());
  if (failure.has_value()) {
    CHECK(failure->user_reported);
    CHECK(failure->span.valid());
    CHECK(failure->message.find("exceeds the object's size") != std::string::npos);
  }
}

MU_TEST(mir, verifier_rejects_overlapping_memcpy_but_allows_memmove) {
  LoweredMir copy(std::string(kMemPrelude) +
                  "int f() {\n"
                  "    Buf b = {};\n"
                  "    // SAFETY: test.\n"
                  "    unsafe { memcpy((&b.data) as void*, (&b.data[1]) as void*, 4); }\n"
                  "    return 0;\n"
                  "}\n");
  CHECK(!copy.diag.has_errors());
  const auto error = copy.verify();
  CHECK(error.has_value());
  if (error.has_value()) CHECK(error->find("overlap") != std::string::npos);

  LoweredMir move(std::string(kMemPrelude) +
                  "int f() {\n"
                  "    Buf b = {};\n"
                  "    // SAFETY: memmove tolerates overlap.\n"
                  "    unsafe { memmove((&b.data) as void*, (&b.data[1]) as void*, 4); }\n"
                  "    return 0;\n"
                  "}\n");
  CHECK(!move.diag.has_errors());
  CHECK(!move.verify().has_value());
}

MU_TEST(mir, verifier_rejects_null_memcpy_with_a_nonzero_length) {
  LoweredMir lowered(std::string(kMemPrelude) +
                     "int f(byte[8]* src) {\n"
                     "    // SAFETY: test.\n"
                     "    unsafe { memcpy((null as void*), src as void*, 4); }\n"
                     "    return 0;\n"
                     "}\n");
  CHECK(!lowered.diag.has_errors());
  const auto error = lowered.verify();
  CHECK(error.has_value());
  if (error.has_value()) CHECK(error->find("null pointer") != std::string::npos);
}

MU_TEST(mir, verifier_requires_unsafe_for_pointer_dereferences) {
  LoweredMir lowered(
      "int read(int* p) {\n"
      "    // SAFETY: the caller passes a valid pointer.\n"
      "    unsafe { return *p; }\n"
      "}\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());
  bool cleared = false;
  for (auto& block : lowered.unit.functions[0].blocks) {
    for (auto& statement : block.stmts) statement.unsafe = false;
    if (block.terminator.has_value()) {
      if (auto* ret = std::get_if<muc::mir::ReturnTerminator>(&*block.terminator)) {
        ret->unsafe = false;
        cleared = true;
      }
    }
  }
  CHECK(cleared);
  const auto error = lowered.verify();
  CHECK(error.has_value());
  if (error.has_value()) {
    CHECK(error->find("pointer dereference") != std::string::npos);
  }
}

MU_TEST(mir, verifier_rejects_unsafe_no_check_outside_unsafe) {
  LoweredMir lowered("int f(int i) { int[3] a = [1, 2, 3]; return a[i]; }\n");
  CHECK(!lowered.diag.has_errors());
  bool changed = false;
  for (auto& block : lowered.unit.functions[0].blocks) {
    for (auto& statement : block.stmts) {
      if (auto* check = std::get_if<muc::mir::CheckBoundsStmt>(&statement.data)) {
        check->policy = muc::mir::CheckPolicy::UnsafeNoCheck;
        statement.unsafe = false;
        changed = true;
      }
    }
  }
  CHECK(changed);
  const auto error = lowered.verify();
  CHECK(error.has_value());
  if (error.has_value()) CHECK(error->find("UnsafeNoCheck") != std::string::npos);
}

MU_TEST(mir, verifier_checks_ref_argument_alignment) {
  LoweredMir lowered(
      "packed struct P { byte tag; int value; }\n"
      "void bump(ref int value) { value += 1; }\n"
      "int main() {\n"
      "    P p = {};\n"
      "    // SAFETY: test.\n"
      "    unsafe { bump(p.value); }\n"
      "    return 0;\n"
      "}\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  bool cleared = false;
  for (auto& function : lowered.unit.functions) {
    for (auto& block : function.blocks) {
      for (auto& statement : block.stmts) {
        if (!std::holds_alternative<muc::mir::CallStmt>(statement.data)) continue;
        const auto& call = std::get<muc::mir::CallStmt>(statement.data);
        if (call.callee.value() >= lowered.unit.functions.size()) continue;
        if (lowered.interner.view(
                lowered.unit.functions[call.callee.value()].name) != "bump") {
          continue;
        }
        statement.unsafe = false;
        cleared = true;
      }
    }
  }
  CHECK(cleared);
  const auto error = lowered.verify();
  CHECK(error.has_value());
  if (error.has_value()) {
    CHECK(error->find("ref argument is not aligned") != std::string::npos);
  }
}

MU_TEST(mir, classifies_unsafe_operations) {
  LoweredMir lowered(
      "/// # Safety\n"
      "/// `p` must point at a live int.\n"
      "unsafe int load(int* p) {\n"
      "  // SAFETY: the caller guarantees p points at a live int.\n"
      "  unsafe { return *p; }\n"
      "}\n"
      "int main() {\n"
      "  int v = 1;\n"
      "  int* p = &v;\n"
      "  // SAFETY: the pointer points at the live local v for the whole block.\n"
      "  unsafe {\n"
      "    int x = *p;\n"
      "    *p = x + 1;\n"
      "    int y = load(p);\n"
      "  }\n"
      "  return v - 2;\n"
      "}\n");
  CHECK(!lowered.diag.has_errors());
  CHECK(!lowered.verify().has_value());

  const muc::mir::MirFunction* main_fn = nullptr;
  const muc::mir::MirFunction* load_fn = nullptr;
  for (const auto& function : lowered.unit.functions) {
    const std::string_view name = lowered.interner.view(function.name);
    if (name == "main") main_fn = &function;
    if (name == "load") load_fn = &function;
  }
  CHECK(main_fn != nullptr);
  CHECK(load_fn != nullptr);
  if (main_fn == nullptr || load_fn == nullptr) return;

  bool saw_access = false;
  bool saw_store = false;
  bool saw_call = false;
  bool saw_note = false;
  for (const auto& block : main_fn->blocks) {
    for (const auto& statement : block.stmts) {
      if (statement.unsafe_kind == muc::mir::UnsafeKind::PointerAccess) saw_access = true;
      if (statement.unsafe_kind == muc::mir::UnsafeKind::PointerStore) saw_store = true;
      if (statement.unsafe_kind == muc::mir::UnsafeKind::UnsafeCall) saw_call = true;
      if (statement.has_safety_note) saw_note = true;
      // Every unsafe statement of main sits in the SAFETY-commented block.
      if (statement.unsafe) CHECK(statement.has_safety_note);
    }
  }
  CHECK(saw_access);
  CHECK(saw_store);
  CHECK(saw_call);
  CHECK(saw_note);

  bool return_access = false;
  for (const auto& block : load_fn->blocks) {
    if (!block.terminator) continue;
    if (const auto* ret = std::get_if<muc::mir::ReturnTerminator>(&*block.terminator)) {
      if (ret->unsafe_kind == muc::mir::UnsafeKind::PointerAccess) return_access = true;
    }
  }
  CHECK(return_access);

  const std::string dump = lowered.dump();
  CHECK(dump.find("unsafe=pointer-access") != std::string::npos);
  CHECK(dump.find("unsafe=pointer-store") != std::string::npos);
  CHECK(dump.find("unsafe=unsafe-call") != std::string::npos);
  CHECK(dump.find("safety-note") != std::string::npos);
}

MU_TEST(mir, nomove_return_keeps_the_copy_path) {
  // Decision A (2026-12-09): a nomove value never takes a storage-level transfer, even
  // when it is a managed struct with no user hooks. The same shape without `nomove`
  // still transfers.
  LoweredMir lowered(
      "class P { int v; }\n"
      "struct Movable { P p; }\n"
      "nomove struct Fixture { P p; }\n"
      "Fixture keep_f(Fixture h) { Fixture fixture_src = h; return fixture_src; }\n"
      "Movable keep_m(Movable h) { Movable movable_src = h; return movable_src; }\n"
      "int main() { return 0; }\n");
  CHECK(!lowered.diag.has_errors());
  if (lowered.diag.has_errors()) return;
  CHECK(!lowered.verify().has_value());

  const std::string dump = lowered.dump();
  CHECK(dump.find("retain fixture_src") != std::string::npos);
  CHECK(dump.find("clear fixture_src") == std::string::npos);
  CHECK(dump.find("clear movable_src") != std::string::npos);
}
