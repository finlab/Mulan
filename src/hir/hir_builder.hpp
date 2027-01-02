// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      typing and name resolution of the AST into HIR
// not:       parsing, layout/ABI, safety facts, or MIR lowering
// pass:      sema → hir
// concept:   HIR building

// The implementation is split by concept under `hir/builder/`:
//   driver.cpp            constructor, pass order, visibility
//   decl_type.cpp         enum/union/variant/struct/interface declarations
//   conformance.cpp       interface signatures and conformance tables
//   symbols.cpp           extern/export symbols and method lookup
//   extensions.cpp        extension methods and synthesized members
//   functions.cpp         function declarations and extern signatures
//   globals.cpp           globals, constants, default arguments
//   builtins.cpp          assert/debug_assert builtins
//   bodies.cpp            function bodies, flow facts, moved-place tracking
//   generic*.cpp          generic resolution and call instantiation
//   instantiate_*.cpp     generic interface/class/variant instantiation
//   type.cpp, traits.cpp  type-expression lowering and type traits
//   comptime.cpp          comptime environment, manifest constants, strings
//   stmt.cpp, place.cpp, assign.cpp, for.cpp, match*.cpp   statements and places
//   expr*.cpp             expression entry points and per-category lowering
// `detail.hpp` holds the helpers shared by those translation units.

#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string_view>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "config/build_config.hpp"
#include "config/compiler_limits.hpp"
#include "config/target_info.hpp"
#include "diag/diagnostic_sink.hpp"
#include "hir/hir.hpp"
#include "source/source_manager.hpp"
#include "syntax/ast/ast.hpp"
#include "types/type_table.hpp"
#include "hir/builder/inference.hpp"

namespace muc {

class StringInterner;

struct InferQueryState;

class HirBuilder {
 public:
  HirBuilder(const ast::Program& program, const SourceManager& sources, StringInterner& interner,
             TypeTable& types, DiagnosticSink& diag,
             std::uint32_t max_nesting = kDefaultMaxNesting);
  // Multi-unit form. `uses[i]` lists the unit indices that unit i directly uses.
  // `lazy_bodies_units` selects library units (the implicit core prelude) whose bodies are
  // built only when a built body references them; empty builds every body eagerly.
  HirBuilder(std::vector<const ast::Program*> programs,
             std::vector<std::vector<std::size_t>> uses, const SourceManager& sources,
             StringInterner& interner, TypeTable& types, DiagnosticSink& diag,
             bool single_threaded = false,
             std::uint32_t max_nesting = kDefaultMaxNesting,
             std::vector<std::uint32_t> lazy_bodies_units = {},
             std::optional<std::uint32_t> entry_unit = std::nullopt,
             std::vector<std::vector<std::pair<std::string, std::size_t>>> use_aliases = {});

  // Always returns a unit; user errors are reported to the sink. Pass functions are declared
  // first so bodies may call functions declared later in the file.
  hir::HirUnit build();

  // RAII-friendly flags used while lowering a spawn callable argument (hir/builder/task.cpp).
  void begin_spawn_callable_check() { ++callable_sendable_depth_; }
  void end_spawn_callable_check() {
    if (callable_sendable_depth_ > 0) --callable_sendable_depth_;
  }

  // Makes the `std.comptime` target/build constants and user defines available as ordinary
  // values (S18.5). The defines map must outlive the build.
  void set_comptime_environment(const TargetInfo& target, const BuildConfig& build,
                                const std::map<std::string, std::string>& defines);

 private:
  struct BodyEntry {
    enum class Kind : std::uint8_t { Ast, UnitInit, UnitCleanup };
    FuncId id;
    const ast::FuncDecl* function = nullptr;
    const ast::BlockStmt* body = nullptr;  // overrides function->body when set
    TypeId owner;      // valid for methods
    LocalId this_local;
    bool is_const_method = false;
    std::uint32_t unit = 0;
    std::vector<std::pair<InternedString, TypeId>> bindings;
    std::vector<std::pair<InternedString, std::int64_t>> value_bindings;
    bool is_static_method = false;
    // Innermost-last "while instantiating ..." notes attached to diagnostics raised in this body.
    std::vector<std::string> instance_notes;
    // Call-site unit for a generic instance, so caller-visible extension overrides participate
    // in formatting lookup without changing declaration-unit name resolution.
    std::optional<std::uint32_t> consumer_unit = std::nullopt;
    Kind kind = Kind::Ast;
  };
  // HIR expression lowering recurses with large frames; the limit is configurable.
  std::uint32_t max_nesting_ = kDefaultMaxNesting;
  std::size_t expr_depth_ = 0;
  bool expr_depth_reported_ = false;
  struct ExprDepthGuard {
    explicit ExprDepthGuard(HirBuilder& builder) : builder_(builder) {
      ++builder_.expr_depth_;
    }
    ~ExprDepthGuard() { --builder_.expr_depth_; }
    HirBuilder& builder_;
  };

  struct FunctionSymbol {
    FuncId id;
    std::uint32_t unit = 0;
    ast::Visibility visibility = ast::Visibility::None;
  };

  struct TypeSymbol {
    TypeId type;
    std::uint32_t unit = 0;
    ast::Visibility visibility = ast::Visibility::None;
  };

  void declare_enums();
  void declare_union_names();
  void declare_struct_names();
  // Declares variant names up front; bodies complete with the other aggregates once their
  // payload types are laid out (declare_struct_bodies / complete_variant_body).
  void declare_variant_names();
  void declare_interfaces();
  void declare_extern_vars();
  void declare_export_vars();
  void declare_global_vars();
  void declare_global_consts();
  // Compile-time unit data: `embed("path")` and constant array initializers lowered to
  // read-only/mutable static storage with a byte initializer (static_data.cpp).
  struct StaticDataInit {
    TypeId type;
    std::vector<std::uint8_t> bytes;
  };
  [[nodiscard]] bool is_embed_call(const ast::CallExpr& call) const;
  [[nodiscard]] std::optional<std::string> embed_path_arg(const ast::CallExpr& call,
                                                          Span span);
  [[nodiscard]] std::optional<std::vector<std::uint8_t>> read_embed_bytes(
      const ast::CallExpr& call, std::size_t& length);
  [[nodiscard]] bool is_static_data_expr(const ast::Expr& expr);
  [[nodiscard]] std::optional<std::vector<std::uint8_t>> eval_static_data(
      const ast::Expr& expr, TypeId type);
  [[nodiscard]] std::optional<StaticDataInit> infer_static_data(const ast::Expr& expr);
  [[nodiscard]] HirExprId build_embed_call(const ast::CallExpr& call, TypeId expected,
                                           Span span);
  [[nodiscard]] bool register_static_unit_data(InternedString name, TypeId type,
                                               bool is_const,
                                               std::vector<std::uint8_t> bytes, Span span,
                                               ast::Visibility visibility);
  // Runtime-initialized unit objects (complex unit const and initialized unsafe unit
  // variables): registration, generated init/cleanup functions, and ordering checks
  // (15 S15.7.R01). Body builders live in `unit_init.cpp`.
  struct ExternVarSymbol {
    TypeId type;
    std::uint32_t unit = 0;
    ast::Visibility visibility = ast::Visibility::Internal;
    // Linker name: the source name for `extern`/`export` (C ABI), a unit-mangled name for
    // language-level unsafe unit variables so same-named globals in different units coexist.
    InternedString symbol;
    // True for storage-backed unit objects: runtime-initialized unit objects and
    // compile-time static data arrays/globals. They are accessed through places so
    // lifecycle/const rules apply.
    bool is_runtime_object = false;
    bool is_const_object = false;
  };
  struct ExternVarRef {
    TypeId type;
    InternedString symbol;
    bool is_runtime_object = false;
    bool is_const_object = false;
  };
  struct UnitObject {
    InternedString name;
    InternedString symbol;
    TypeId type;
    std::uint32_t unit = 0;
    bool is_const = false;
    std::uint32_t order = 0;
    const ast::Expr* init = nullptr;
    Span span{};
    HirExprId init_expr{};
    HirStmtId init_body{};
  };
  std::vector<UnitObject> unit_objects_;
  std::unordered_map<InternedString, std::size_t> unit_object_index_;
  [[nodiscard]] bool register_runtime_unit_object(InternedString name, TypeId type,
                                                  bool is_const, std::uint32_t order,
                                                  const ast::Expr* init, Span span,
                                                  ast::Visibility visibility);
  void declare_unit_init_functions();
  void build_unit_init_body(const BodyEntry& entry);
  void build_unit_cleanup_body(const BodyEntry& entry);
  void validate_unit_init();
  [[nodiscard]] UnitObject* find_unit_object(InternedString symbol);
  [[nodiscard]] hir::HirPlace build_unit_object_place(const ExternVarRef& ref, Span span,
                                                      std::string_view access);
  [[nodiscard]] HirExprId build_unit_object_read(const ExternVarRef& ref, Span span);
  [[nodiscard]] FuncId ensure_extern_helper(std::string_view name, TypeId return_type,
                                            const std::vector<TypeId>& param_types, Span span);
  // Registers simple built-in scalar manifest constants before aggregate field/global types
  // are lowered, so `const int N = ...; struct S { int[N] a; }` works; complex constants
  // (including sizeof/offsetof/imported values) are processed by declare_global_consts.
  void predeclare_manifest_consts();
  void declare_struct_bodies();
  // An `extern` declaration matches an already-declared extern with the same C signature;
  // duplicate bindings across units share one symbol instead of conflicting.
  [[nodiscard]] bool extern_signature_matches(const ast::FuncDecl& declaration,
                                              const hir::HirFunction& existing);
  [[nodiscard]] bool same_extern_signature(const hir::HirFunction& left,
                                           const hir::HirFunction& right) const;
  // Overload identity: same arity, parameter modes (top-level const normalized) and
  // referent/value types; return type and `noexcept` do not participate (S06.3.R01.1).
  [[nodiscard]] bool same_mulan_signature(const hir::HirFunction& left,
                                          const hir::HirFunction& right) const;
  // Method overload identity: same parameter types/modes after the implicit receiver.
  [[nodiscard]] bool same_method_signature(const ast::FuncDecl& method,
                                           const hir::HirFunction& existing,
                                           bool is_static);
  // Completes the prelude `String` layout before variants: variant payloads need its size,
  // and the library declaration only uses scalar/dynamic-array fields.
  void complete_prelude_string_body();
  void declare_extensions();
  void validate_manual_lifecycle();
  void validate_manual_lifecycle_for(TypeId type, const ast::StructDecl* declaration);
  // Generic instances appear while building bodies, so they are validated afterwards.
  void validate_generic_manual_lifecycle();
  void check_conformance();
  void declare_functions();
  struct GenericFuncDecl;
  // Compiler-recognized builtins: `std.debug` assertions (S18.5.R12) and `std.mem`
  // placement construction/destruction (S13.3.R04/R05).
  enum class BuiltinKind {
    Assert, DebugAssert, ConstructAt, DestroyAt, ArrayFromBlock,
    AtomicLoad, AtomicStore, AtomicSwap, AtomicFetchAdd, AtomicFetchSub, AtomicFetchAnd,
    AtomicFetchOr, AtomicFetchXor, AtomicCompareExchange, AtomicCompareExchangeWeak,
    AtomicFence, SpinHint,
    TaskGroupSpawn, ThreadSpawnRaw, FiberSpawnRaw, FiberBlockingSpawnRaw,
  };
  struct BuiltinSymbol {
    FuncId id;
    std::uint32_t unit = 0;
    ast::Visibility visibility = ast::Visibility::None;
  };
  [[nodiscard]] bool validate_builtin_function(const ast::FuncDecl& declaration,
                                               const hir::HirFunction& lowered,
                                               std::uint32_t unit, ast::Visibility visibility,
                                               FuncId id);
  [[nodiscard]] std::optional<BuiltinKind> builtin_call_kind(const ast::CallExpr& call);
  [[nodiscard]] HirStmtId build_builtin_assert(const ast::CallExpr& call, BuiltinKind kind,
                                               Span span);
  [[nodiscard]] HirExprId build_builtin_construct_at(const ast::CallExpr& call, Span span);
  [[nodiscard]] HirStmtId build_builtin_destroy_at(const ast::CallExpr& call, Span span);
  [[nodiscard]] HirExprId build_builtin_array_from_block(const ast::CallExpr& call, Span span);
  // std.atomic builtins and Atomic<T> method interception (hir/builder/atomic.cpp).
  [[nodiscard]] std::optional<BuiltinKind> atomic_builtin_kind_for(
      std::string_view name) const;
  [[nodiscard]] std::optional<TypeId> atomic_element_type(TypeId type) const;
  [[nodiscard]] bool is_memory_order_type(TypeId type) const;
  // std-library type identification for declared capability overrides (16 S16.1.R08.4).
  [[nodiscard]] bool is_std_type(TypeId type, std::string_view unit_name,
                                 std::string_view type_name) const;
  [[nodiscard]] std::optional<TypeId> std_generic_type_argument(
      TypeId type, std::string_view unit_name, std::string_view type_name) const;
  [[nodiscard]] std::optional<std::vector<TypeId>> std_generic_type_arguments(
      TypeId type, std::string_view unit_name, std::string_view type_name) const;
  // Library-declared sendable/shareable class handles use the shared-class atomic RC even
  // though their const-view capability comes from the library contract, not lock{}.
  [[nodiscard]] bool is_std_declared_shared_class(TypeId type) const;
  [[nodiscard]] std::optional<hir::AtomicOrder> atomic_order_argument(
      const ast::Expr* expression, Span span);
  [[nodiscard]] HirExprId build_builtin_atomic(const ast::CallExpr& call, BuiltinKind kind,
                                               Span span);
  [[nodiscard]] std::optional<HirExprId> build_atomic_method_call(
      const ast::CallExpr& call, const ast::FieldExpr& member, const hir::HirPlace& receiver,
      TypeId receiver_type, Span span);
  // std.task / std.thread compiler support (hir/builder/task.cpp): lifted wrappers around
  // callable delegates with a task boundary, and the spawn builtins.
  struct TaskWrapper {
    FuncId function;
    TypeId env_type;
  };
  [[nodiscard]] TaskWrapper lift_task_wrapper(TypeId delegate_type, TypeId result_type,
                                              bool has_result, Span span);
  [[nodiscard]] HirExprId build_builtin_task_group_spawn(const ast::CallExpr& call,
                                                         Span span);
  [[nodiscard]] HirExprId build_builtin_thread_spawn_raw(const ast::CallExpr& call,
                                                         Span span);
  [[nodiscard]] HirExprId build_builtin_fiber_spawn_raw(const ast::CallExpr& call,
                                                        Span span);
  [[nodiscard]] HirExprId build_builtin_fiber_blocking_spawn_raw(const ast::CallExpr& call,
                                                                 Span span);
  void validate_spawn_callable_capture(TypeId type, InternedString name, bool is_ref,
                                       bool is_this, bool is_weak, Span span);
  [[nodiscard]] bool is_std_thread_spawn_generic(const GenericFuncDecl* declaration) const;
  [[nodiscard]] bool delegate_expr_sendable(HirExprId expression) const;
  void note_delegate_local_init(LocalId local, HirExprId init);
  [[nodiscard]] bool spawn_callable_check_active() const {
    return callable_sendable_depth_ > 0;
  }
  [[nodiscard]] std::optional<FuncId> find_unit_function(std::uint32_t unit,
                                                         std::string_view name);
  [[nodiscard]] std::optional<TypeId> find_unit_type(std::uint32_t unit,
                                                     std::string_view name);
  std::optional<BuiltinSymbol> assert_builtin_;
  std::optional<BuiltinSymbol> debug_assert_builtin_;
  std::optional<BuiltinSymbol> construct_at_builtin_;
  std::optional<BuiltinSymbol> destroy_at_builtin_;
  std::optional<BuiltinSymbol> array_from_block_builtin_;
  std::optional<BuiltinSymbol> task_group_spawn_builtin_;
  std::optional<BuiltinSymbol> thread_spawn_raw_builtin_;
  std::optional<BuiltinSymbol> fiber_spawn_raw_builtin_;
  std::optional<BuiltinSymbol> fiber_blocking_spawn_raw_builtin_;
  std::unordered_map<std::string, BuiltinSymbol> atomic_builtins_;
  int callable_sendable_depth_ = 0;
  std::unordered_map<std::uint32_t, bool> safe_delegate_exprs_;
  std::unordered_map<std::uint64_t, bool> safe_delegate_locals_;
  bool debug_assertions_ = true;
  void synthesize_default_constructors();
  // Builds bodies: every non-lazy body, then the lazy bodies reachable from them.
  void build_bodies();
  // Computes shareable/const_shareable for every shared class after all bodies exist.
  void finalize_shared_classes();
  void build_function_body(const BodyEntry& entry);

  // Builder-local generic inference (issue 451): inference variables live for the
  // duration of one enclosing expression lowering and are substituted before HIR is
  // finalized.
  void begin_inference();
  void finish_inference(bool root);
  [[nodiscard]] TypeId add_inference_var(InternedString param, Span span);
  [[nodiscard]] bool inference_active() const { return inference_ != nullptr; }
  [[nodiscard]] bool unify_inference(TypeId pattern, TypeId actual,
                                     InferenceOrigin origin, Span span);
  [[nodiscard]] TypeId substitute_inference_type(TypeId type);
  [[nodiscard]] TypeId resolve_target_expected(TypeId expected);
  void refresh_inference_journal();
  [[nodiscard]] bool inference_mentions_type(TypeId type, TypeId var) const;
  [[nodiscard]] HirStmtId build_block(const ast::BlockStmt& block);
  // Lowers a block's statements into an existing block with the block's lexical scope.
  void build_block_into(const ast::BlockStmt& block, hir::HirBlock& out);
  [[nodiscard]] HirStmtId build_stmt(const ast::Stmt& stmt);
  [[nodiscard]] HirStmtId build_stmt_impl(const ast::Stmt& stmt);
  // Statements emitted while lowering an expression (rvalue materialization).
  std::vector<HirStmtId> pending_stmts_;
  // Whether the expression root currently being lowered allows `implicit` conversion on its
  // final expected-type coercion (assignments and operator operands suppress it).
  std::vector<bool> implicit_conversion_stack_;
  // Why the last `try_implicit_conversion` found no viable constructor (an unmet `where`
  // constraint); read by `coerce` to pick a more specific diagnostic.
  std::string implicit_conversion_unmet_;
  [[nodiscard]] HirStmtId build_assignment(const ast::AssignStmt& assign);
  // Compound assignments read and write one place; materialize each index once and return a
  // write-only copy whose projections reference distinct read nodes.
  [[nodiscard]] hir::HirPlace compound_write_place(hir::HirPlace* place, Span span);
  [[nodiscard]] HirStmtId build_local_declaration(TypeId type, bool is_const,
                                                  InternedString name,
                                                  const ast::Expr* init_expr, Span span,
                                                  HirExprId prebuilt_init = {},
                                                  bool is_ref = false,
                                                  const ast::Expr* guard_expr = nullptr);
  void check_local_initialized(LocalId local, Span span);
  void check_const_field_write(const hir::HirPlace& place, Span span);
  [[nodiscard]] std::vector<HirStmtId> build_member_initializers(
      const ast::FuncDecl* function, TypeId owner, bool synthesized = false);
  [[nodiscard]] HirStmtId build_match(const ast::Expr* scrutinee,
                                      const std::vector<ast::MatchArmAst>& arms, Span span,
                                      LocalId result_local = {},
                                      TypeId result_type = {});
  [[nodiscard]] HirStmtId build_match_arm_body(const ast::MatchArmAst& arm,
                                               LocalId result_local, TypeId result_type);
  [[nodiscard]] HirExprId build_match_expression(const ast::MatchExpr& expr,
                                                 TypeId expected = TypeId{});
  // Builds a value-form block (05 S05.1.R04/R05): preceding statements run in the block
  // scope, the final non-void expression statement yields the block value; a definitely
  // diverging block yields no value (invalid return).
  // Moves/copies/constructs `value` into an already-declared destination local (used by
  // value-form blocks to preserve copy/move hook semantics).
  bool emit_value_into_local(LocalId destination, TypeId type, HirExprId value, Span span,
                             std::vector<HirStmtId>& out);
  [[nodiscard]] HirExprId build_unsafe_value_expression(const ast::UnsafeValueExpr& expr,
                                                        TypeId expected, Span span);
  [[nodiscard]] HirStmtId build_variant_guarded_match(
      const ast::Expr* scrutinee_expr, const std::vector<ast::MatchArmAst>& arms, Span span,
      HirExprId scrutinee, TypeId type, LocalId result_local, TypeId result_type);
  [[nodiscard]] HirStmtId build_for_in(const ast::ForInStmt& for_in);
  [[nodiscard]] HirStmtId build_for_in_range(const ast::ForInStmt& for_in);
  [[nodiscard]] HirStmtId build_for_in_container(const ast::ForInStmt& for_in,
                                                 const hir::HirPlace& iterable,
                                                 TypeId owner);
  [[nodiscard]] HirStmtId build_for_in_cursor(const ast::ForInStmt& for_in,
                                              const hir::HirPlace& iterable,
                                              TypeId owner);
  // By-value for-in binding through the element's copy hook: declares the loop variable in
  // the iteration scope (zeroed) and copy-constructs it there, so each iteration owns its
  // own copy and destroys it at the end of the body.
  [[nodiscard]] HirStmtId bind_for_in_copy_value(LocalId value_local, TypeId element,
                                                 HirExprId element_value, FuncId copy_hook,
                                                 Span span);
  // Guarded iteration (S05.2.R04.11): `for ref`/`for const ref` over reference-storage
  // (class or dynamic array) acquires one borrow guard for the loop's scope; value and
  // struct/static-array iteration needs none.
  HirStmtId borrow_guard(TypeId owner, const hir::HirPlace& source, bool by_reference,
                         Span span);
  // Conservative "all paths return": returns, or an `if/else` whose branches both do.
  [[nodiscard]] bool always_returns(HirStmtId statement) const;
  // Whether `statement` contains a `break` bound to the enclosing loop (not a nested loop).
  [[nodiscard]] bool loop_has_break(HirStmtId statement) const;
  // Conservative syntactic "definitely diverging" predicate (05 S05.1.R05): a `return`,
  // `throw`, `break`, or `continue` leaves the current expression/function. `break`/
  // `continue` inside a loop nested in the analyzed block are absorbed by that loop.
  [[nodiscard]] bool ast_block_diverges(const ast::BlockStmt& block,
                                        bool break_absorbed = false) const;
  [[nodiscard]] bool ast_stmt_diverges(const ast::Stmt& statement,
                                       bool break_absorbed = false) const;
  [[nodiscard]] bool ast_expr_diverges(const ast::Expr& expr) const;
  [[nodiscard]] HirExprId build_expr(const ast::Expr& expr, TypeId expected,
                                    bool want_ref_pointer = false,
                                    bool allow_implicit = true);
  [[nodiscard]] HirExprId build_binary_expression(const ast::BinaryExpr& binary, TypeId expected);
  [[nodiscard]] HirExprId build_nonbinary_expression(const ast::Expr& expr, TypeId expected,
                                                    bool want_ref_pointer);
  // Per-node expression lowering, one translation unit per expression category.
  [[nodiscard]] HirExprId build_literal_expression(const ast::Expr& expr, TypeId expected);
  [[nodiscard]] HirExprId build_string_expression(const ast::Expr& expr, TypeId expected);
  [[nodiscard]] HirExprId build_identifier_expression(const ast::Expr& expr, TypeId expected);
  // A named function used as a value: one-word function pointer carrying the function id.
  [[nodiscard]] HirExprId build_function_value(FuncId function, Span span);
  // `Type.method` / `Type<Args>.method` in value position (06 S06.2.R04.4).
  [[nodiscard]] HirExprId build_static_method_value(TypeId owner, InternedString name,
                                                   Span span);
  [[nodiscard]] HirExprId build_this_expression(const ast::Expr& expr, TypeId expected);
  [[nodiscard]] HirExprId build_field_expression(const ast::Expr& expr, TypeId expected);
  [[nodiscard]] HirExprId build_index_expression(const ast::Expr& expr, TypeId expected);
  [[nodiscard]] HirExprId build_para_expression(const ast::Expr& expr, TypeId expected);
  [[nodiscard]] HirExprId build_unary_expression(const ast::Expr& expr, TypeId expected);
  [[nodiscard]] HirExprId build_if_expression(const ast::IfExpr& expr, TypeId expected);
  [[nodiscard]] HirStmtId build_if_expression_block(
      const ast::BlockStmt& block, LocalId result, TypeId result_type, Span span,
      const std::vector<HirStmtId>* prelude = nullptr,
      const std::vector<HirStmtId>* suffix = nullptr);
  [[nodiscard]] HirExprId build_value_block_expr(const ast::BlockStmt* block, TypeId expected,
                                                 Span span, DiagId missing_diag,
                                                 std::string_view missing_message);
  [[nodiscard]] HirExprId build_value_block_parts(const ast::BlockStmt* block,
                                                  const ast::Expr* tail_expr, TypeId expected,
                                                  Span span, DiagId missing_diag,
                                                  std::string_view missing_message,
                                                  bool* diverged_out = nullptr);
  [[nodiscard]] HirExprId build_is_expression(const ast::Expr& expr, TypeId expected);
  [[nodiscard]] HirExprId build_cast_expression(const ast::Expr& expr, TypeId expected);
  [[nodiscard]] HirExprId build_question_expression(const ast::Expr& expr, TypeId expected);
  [[nodiscard]] HirExprId build_sizeof_expression(const ast::Expr& expr, TypeId expected);
  [[nodiscard]] HirExprId build_typeof_expression(const ast::Expr& expr, TypeId expected);
  [[nodiscard]] HirExprId build_type_info_query(HirExprId value, hir::TypeInfoQuery query,
                                                Span span);
  [[nodiscard]] HirExprId build_type_info_name(HirExprId value, Span span);
  [[nodiscard]] HirExprId build_offsetof_expression(const ast::Expr& expr, TypeId expected);
  [[nodiscard]] HirExprId build_new_expression(const ast::Expr& expr, TypeId expected);
  [[nodiscard]] HirExprId build_array_literal_expression(const ast::Expr& expr,
                                                         TypeId expected);
  [[nodiscard]] HirExprId build_bracketed_array_literal(const ast::ArrayLiteralExpr& literal,
                                                        TypeId expected, Span span);
  [[nodiscard]] HirExprId build_struct_brace_literal(TypeId type,
                                                      const ast::ArrayLiteralExpr& literal,
                                                      Span span);
  [[nodiscard]] HirExprId build_union_brace_literal(TypeId type,
                                                     const ast::ArrayLiteralExpr& literal,
                                                     Span span);
  [[nodiscard]] bool has_user_constructor(TypeId type) const;
  // `U()`, `U(expr)`, or `U(name = expr)`: a value-type construction for a union.
  [[nodiscard]] HirExprId build_union_construction(TypeId type, const ast::CallExpr& call,
                                                   Span span);
  // Aggregate construction of a struct (declared or generic instance) from
  // positional or named call arguments.
  [[nodiscard]] HirExprId build_struct_aggregate_construction(TypeId type,
                                                              const ast::CallExpr& call,
                                                              Span span, bool any_named);
  [[nodiscard]] HirExprId build_call_expression(const ast::CallExpr& call,
                                                const ast::Expr& expr, TypeId expected,
                                                bool want_ref_pointer);
  [[nodiscard]] HirExprId build_field_call_expression(const ast::CallExpr& call,
                                                      const ast::Expr& expr, TypeId expected,
                                                      bool want_ref_pointer,
                                                      bool promoted_receiver = false);
  [[nodiscard]] HirExprId build_identifier_call_expression(const ast::CallExpr& call,
                                                           const ast::Expr& expr,
                                                           TypeId expected,
                                                           bool want_ref_pointer);
  [[nodiscard]] HirExprId build_named_type_call(TypeId named_type, InternedString callee_name,
                                                const ast::CallExpr& call,
                                                const ast::Expr& expr, TypeId expected);
  // Builds a generic struct value from a constructor/aggregate call once its instance is
  // known (shared by explicit/expected targets and argument inference).
  [[nodiscard]] HirExprId build_generic_struct_value(TypeId struct_type,
                                                     const ast::CallExpr& call, Span span);
  // Infers generic type arguments for a bare generic struct/class construction from the
  // argument types (10 S10.4.R02.3). Reports a diagnostic and returns nullopt when a
  // type parameter stays unbound or evidence conflicts.
  [[nodiscard]] std::optional<std::vector<TypeId>> infer_generic_construction_types(
      const ast::StructDecl& declaration, const std::vector<ast::Expr*>& args, Span span,
      bool diagnose = true);
  [[nodiscard]] HirExprId build_lambda_expression(const ast::LambdaExpr& lambda, TypeId expected);
  std::optional<TypeId> statement_return_type(HirStmtId statement);
  std::uint32_t lambda_counter_ = 0;
  // Where a value's borrows come from: this frame, and/or parameters of some enclosing
  // function (a parameter carries a borrow only if some caller passes one). Parameter
  // origins are tagged with their function so lambda captures keep the right index space.
  struct EscapeOrigins {
    bool frame = false;
    int frame_depth = 0;
    std::set<std::pair<std::uint32_t, std::uint32_t>> params;  // (function, parameter index)
    [[nodiscard]] bool empty() const { return !frame && params.empty(); }
  };
  std::unordered_map<std::uint32_t, EscapeOrigins> origins_;
  // Parameter effects: a caller passing a borrowed delegate to one of these positions lets
  // the borrow escape the callee. Known only after every body is built, hence the worklist.
  struct ParamEdge {
    std::uint32_t from_func = 0;
    std::uint32_t from_param = 0;
    std::uint32_t to_func = 0;
    std::uint32_t to_param = 0;
  };
  struct PendingCallEscape {
    Span span;
    std::uint32_t callee = 0;
    std::uint32_t param = 0;
  };
  std::vector<std::pair<std::uint32_t, std::uint32_t>> escape_seeds_;
  std::vector<ParamEdge> param_edges_;
  std::vector<PendingCallEscape> pending_call_escapes_;
  [[nodiscard]] EscapeOrigins expr_origins(HirExprId value) const;
  void merge_origins(LocalId local, const EscapeOrigins& origins);
  void seed_parameter_origins();
  // Marks the parameter origins as escaping their function; frame origins are diagnosed by
  // the caller, which has the more specific message.
  void note_escape(const EscapeOrigins& origins);
  void note_call_arguments(FuncId callee, std::size_t first_param,
                           const std::vector<HirExprId>& args, Span span);
  void note_unknown_call_arguments(const std::vector<HirExprId>& args, Span span);
  void resolve_param_escapes();
  // Whether writing through this place's base can outlive the current frame.
  [[nodiscard]] bool aliases_caller_storage(const hir::HirPlace& place) const;
  [[nodiscard]] bool current_is_constructor() const {
    return current_func_id_.valid() &&
           constructor_functions_.contains(current_func_id_.value());
  }
  [[nodiscard]] bool current_is_destructor() const {
    if (!current_func_id_.valid()) return false;
    for (const auto& entry : dtor_ids_) {
      if (entry.second == current_func_id_) return true;
    }
    return false;
  }
  // Whether a value of this type can hold a delegate (directly or in a field/element).
  [[nodiscard]] bool type_carries_delegate(TypeId type) const;
  [[nodiscard]] bool type_carries_delegate(TypeId type,
                                           std::unordered_set<std::uint32_t>& seen) const;
  [[nodiscard]] HirExprId coerce(HirExprId value, TypeId expected, Span span);
  [[nodiscard]] HirExprId build_argument(const ast::Expr& argument,
                                         const hir::HirLocal& parameter, Span span);
  // Applies the by-value argument rules to a converted argument: copyability checks, the
  // derived-aggregate move marker, and the temporary materialization that lets a moved
  // handle or derived aggregate transfer into the callee.
  [[nodiscard]] HirExprId adapt_value_argument(HirExprId value, TypeId parameter_type,
                                               Span span);
  // Builds arguments for a call through a function pointer or delegate, applying the
  // callable type's parameter modes (by-value vs ref / const ref) at the call site.
  [[nodiscard]] std::vector<HirExprId> build_callable_call_arguments(
      const TypeInfo& signature, const std::vector<ast::Expr*>& call_args, Span span);
  [[nodiscard]] hir::HirFunction& apply_returns_ref(hir::HirFunction& function);
  // A borrow return needs a referent: `ref void` is meaningless (06 S06.1.R03.3).
  // The statically guaranteed alignment of a place address. Unknown (nullopt) through
  // dynamic indices, pointer dereferences, and class-handle fields.
  [[nodiscard]] std::optional<std::uint32_t> place_alignment(
      const hir::HirPlace& place) const;
  // Diagnoses a safe-code binding of an under-aligned place to a reference-like position.
  void require_aligned_place(const hir::HirPlace& place, TypeId referent, Span span,
                             const char* what);
  void check_ref_return_type(const hir::HirFunction& function, Span span);
  [[nodiscard]] HirExprId read_ref_result(HirExprId call, Span span);
  [[nodiscard]] HirExprId ref_argument(HirExprId value, FuncId callee, Span span);
  // Materializes the receiver of a move method into an owned temporary. Copyable lvalues are
  // copied; move-only lvalues require an explicit `(move value)` receiver.
  [[nodiscard]] std::optional<hir::HirPlace> prepare_move_receiver(
      const ast::Expr& receiver_expr, TypeId receiver_type, Span span, bool via_pointer,
      const std::optional<hir::HirPlace>& receiver_place);
  [[nodiscard]] HirExprId ref_argument_for(HirExprId value,
                                           const hir::HirLocal& parameter, Span span);
  [[nodiscard]] HirExprId build_generic_ref_argument(
      const ast::Expr& argument, const ast::Param& parameter,
      std::optional<InternedString> type_parameter, Span span);
  std::optional<hir::HirPlace> resolve_ref_assignment_place(const ast::Expr& target,
                                                            Span span, bool* handled,
                                                            bool for_write = true);
  [[nodiscard]] std::optional<FuncId> direct_callee(const ast::CallExpr& call);
  [[nodiscard]] bool validate_default_arguments(
      const std::vector<ast::Param>& params, bool allowed, Span span,
      bool defer_const_expression = false);
  void store_default_arguments(FuncId function, const std::vector<ast::Param>& params,
                               std::size_t offset, bool prebuild = false);
  void fill_default_arguments(FuncId function, std::vector<HirExprId>& args, Span span);
  [[nodiscard]] HirExprId materialize_copy(HirExprId value, Span span);
  // Rewrites a `move`-marked aggregate place read into HirMove so consumers run the move
  // hook or storage transfer instead of copying the borrowed place.
  [[nodiscard]] HirExprId as_moved_value(HirExprId value);
  // Builds a variant-constructor payload argument; a `move` of a struct/variant/union
  // place becomes HirMove so MIR runs the move hook instead of a bitwise payload store.
  HirExprId build_variant_payload(const ast::Expr& argument, TypeId payload);
  // True when a value expression denotes a readable place (place read, pointer deref, or a
  // const-only conversion around one); such values still have an owner and must be copied.
  [[nodiscard]] bool is_place_value(HirExprId value) const;
  // Resolves a place-valued expression to its underlying place for reference arguments.
  [[nodiscard]] std::optional<hir::HirPlace> value_reference_place(
      HirExprId value, Span span, HirExprId* source_value = nullptr);
  // Assignment into a variant whose payload declares hooks: same-alternative assignment
  // calls member assignment hooks; a different alternative destroys the old payload and
  // copy/move-constructs the new one (07 S07.4.R07.5).
  [[nodiscard]] HirStmtId build_variant_assignment(const hir::HirPlace& destination,
                                                   HirExprId value, bool moving, Span span);
  // Initializes a fresh (zero-initialized) aggregate member/variable `destination` from
  // `value`: hook-bearing structs and variants use their copy/move constructor hook;
  // a move of a hook-free aggregate transfers the storage and zeroes the source.
  void emit_fresh_init(std::vector<HirStmtId>& out, const hir::HirPlace& destination,
                       HirExprId value, TypeId type, bool moving, Span span);
  // Wraps `value` in an implicit conversion when allowed; false means the types do not unify.
  bool convert_to(HirExprId& value, TypeId expected, bool allow_implicit = true);
  [[nodiscard]] bool implicit_conversion_allowed() const {
    return implicit_conversion_stack_.empty() || implicit_conversion_stack_.back();
  }
  [[nodiscard]] bool can_convert_to_elements(TypeId source, TypeId target) const;
  [[nodiscard]] HirExprId build_elements_view_conversion(HirExprId value, TypeId target,
                                                         Span span);
  [[nodiscard]] bool can_implicitly_convert(TypeId from, TypeId to) const;
  bool try_implicit_conversion(HirExprId& value, TypeId expected, Span span);
  [[nodiscard]] HirExprId make_error(Span span);
  [[nodiscard]] HirExprId zero_expr(TypeId type, Span span);
  // The value used where an initializer omits a field: construct it when its type has a
  // zero-argument constructor, otherwise use the type's default value.
  [[nodiscard]] HirExprId default_field_value(TypeId type, Span span);
  // The language default value of a type (S07.3.R03): scalar zero, enum first member,
  // pointer/function/delegate null, union zero bytes, variant first alternative, static
  // array recursive default, struct default constructor or field defaults.
  [[nodiscard]] HirExprId default_value(TypeId type, Span span);
  // True when `default_value(type)` is the all-zero bit pattern. Used to emit one HirZero
  // for large default-initialized static arrays instead of expanding every element.
  [[nodiscard]] bool default_value_is_zero(TypeId type);
  // Evaluates a const field's default member initializer in the declaring unit/owner context.
  [[nodiscard]] HirExprId build_default_member_initializer(
      const ast::StructDecl* declaration, TypeId owner, const ast::FieldDecl& field,
      TypeId field_type, LocalId literal_this = LocalId{});
  // S11.2.R01.7: a default member initializer may reference only fields declared earlier.
  void check_default_member_initializer_order(const ast::StructDecl* declaration,
                                              std::size_t field_index,
                                              const ast::Expr& value_expr);
  [[nodiscard]] const ast::StructDecl* find_struct_declaration(TypeId type) const;
  // Built-in identifiers (S01.3.R02) cannot be declared as user symbols. Emits a diagnostic
  // and returns false when `name` shadows one.
  bool check_shadowing_identifier(InternedString name, Span span,
                                  std::string_view kind);
  void check_reserved_declarations();
  // S10.3.R01.4 / S10.3.R05.5: a type parameter must not shadow an enclosing type
  // parameter or a visible user type name.
  void check_type_parameter_shadowing();

  TypeId lower_type(const ast::TypeExpr& type);
  TypeId lower_type_impl(const ast::TypeExpr& type);
  [[nodiscard]] TypeId place_type(const hir::HirPlace& place);
  // Whether the projected place is a const view, following the root local and the
  // field/index/class-deref path without changing `place_type` (11 S11.1.R01.3).
  [[nodiscard]] bool place_is_const(const hir::HirPlace& place);
  // AST-only constness probe for overload ranking; never builds HIR or reports diagnostics.
  [[nodiscard]] bool guess_place_is_const(const ast::Expr& expr, std::size_t depth = 0);
  // Declaration-level readonly class/struct (`const class` / `const struct`, decision 109).
  [[nodiscard]] bool is_const_object_type(TypeId type) const;
  [[nodiscard]] bool is_this_object_place(const hir::HirPlace& place) const;
  [[nodiscard]] bool place_writes_const_object(const hir::HirPlace& place,
                                               hir::HirPlace* object) const;
  void check_const_object_write(const hir::HirPlace& place, Span span);
  void check_const_object_call(TypeId receiver_type, const hir::HirPlace& receiver,
                               bool callee_is_const, Span span);
  [[nodiscard]] std::optional<hir::HirPlace> resolve_place(const ast::Expr& target,
                                                           bool suppress_unknown = false);
  [[nodiscard]] std::optional<hir::HirPlace> resolve_place_impl(const ast::Expr& target,
                                                                bool suppress_unknown = false);
  // Local `ref`/`const ref` bindings: the root place stays frozen for the binding's
  // lexical scope (root stability/alias exclusion; no NLL in 0.1).
  struct LocalBorrow {
    LocalId ref_local;
    LocalId root_local;
    bool is_const = false;
    // Guard bindings share the block-scoped vector so block exit releases them; they are
    // not ref bindings for ref-alias checks.
    bool is_guard = false;
    bool disabled = false;
  };
  struct GuardRootInfo {
    LocalId root{};
    LocalId consumed{};
  };
  [[nodiscard]] LocalId effective_ref_root(LocalId local) const;
  void check_local_borrow_access(const hir::HirPlace& place, Span span, bool write);
  void check_local_borrow_move(const hir::HirPlace& place, Span span);
  void check_local_borrow_borrow(LocalId root, bool is_const, Span span);
  // std.sync guard root binding/escape enforcement (16 S16.1.R07).
  [[nodiscard]] bool is_sync_guard_type(TypeId type) const;
  [[nodiscard]] bool type_contains_sync_guard(TypeId type) const;
  [[nodiscard]] std::optional<LocalId> guard_root_of_local(LocalId local) const;
  void bind_guard_root(LocalId guard_local, LocalId root, Span span);
  void release_guard_root(LocalId guard_local);
  void bind_declared_guard(LocalId guard_local, TypeId type, const ast::Expr* root_expr,
                           Span span);
  void bind_assigned_guard(LocalId guard_local, TypeId type, const ast::Expr& value,
                           Span span);
  [[nodiscard]] GuardRootInfo guard_root_of_expr(const ast::Expr& expr, Span span);
  void check_guard_root_stable(const hir::HirPlace& place, Span span, const char* action);
  void check_guard_return_root(TypeId returned_type, const ast::Expr* value, Span span);
  void check_guard_storage_type(TypeId type, Span span, const char* context);
  [[nodiscard]] std::optional<LocalId> ref_call_root(const ast::Expr& init,
                                                      const hir::HirExpr* pointer,
                                                      Span span);
  [[nodiscard]] std::optional<hir::HirPlace> build_global_place(
      const ast::Expr& target, Span span);
  // `a.b.Name`: the innermost field chain flattened to [base, f1, ...] (S15.3.R03).
  [[nodiscard]] static bool flatten_field_chain(const ast::Expr& expr,
                                                std::vector<InternedString>& names);
  struct QualifiedName {
    std::uint32_t unit = 0;
    std::string unit_name;
    std::vector<InternedString> trailing;
  };
  struct UnitPrefixResolution {
    enum class Status { NotUnit, Found, Ambiguous, NotImported, Private };
    Status status = Status::NotUnit;
    std::uint32_t unit = 0;
    std::string full_name;
    std::vector<std::string> candidates;
  };
  // Resolves a written unit qualifier (`utf8`, `string.utf8`, `std.string.utf8`) against
  // the current unit's direct imports and aliases using the strict segment-suffix rule
  // (S15.3.R03). Does not report diagnostics; callers use report_unit_prefix_error.
  [[nodiscard]] UnitPrefixResolution resolve_unit_prefix(std::string_view prefix) const;
  void report_unit_prefix_error(const UnitPrefixResolution& resolution,
                                std::string_view prefix, Span span,
                                std::optional<DiagId> not_unit_id = std::nullopt);
  // Splits a qualified reference into its (strictly resolved) unit prefix and tail.
  [[nodiscard]] std::optional<QualifiedName> split_qualified_name(const ast::Expr& expr,
                                                                  Span span,
                                                                  bool report = true);
  // Evaluates a non-place expression into a temp local so field/method access can use it.
  [[nodiscard]] std::optional<hir::HirPlace> materialize_place(const ast::Expr& target);
  [[nodiscard]] HirExprId build_index(const ast::Expr& index, Span span);
  LocalId add_local(InternedString name, TypeId type, bool is_param, bool is_const, Span span,
                    bool is_ref = false);
  // Total leaf elements of a (possibly nested) static array type; false when the product
  // exceeds `limit`.
  [[nodiscard]] bool static_array_element_count(TypeId type, std::uint64_t limit,
                                                std::uint64_t& total) const;
  [[nodiscard]] std::optional<LocalId> find_local(InternedString name) const;
  [[nodiscard]] std::optional<FuncId> find_function(InternedString name);
  // Visible non-extern function declarations for an unqualified name. A current-unit
  // declaration shadows imported declarations with the same signature; different
  // signatures stay together as overload candidates (S15.5.R02.3, S06.3.R01.2).
  [[nodiscard]] std::vector<FuncId> visible_functions(InternedString name) const;
  // Resolves an overloaded free-function call from the argument list. `handled` is false
  // for names without an overload set; when handled, an invalid id means an error was
  // already reported (no viable candidate or an ambiguous call).
  struct OverloadResolution {
    FuncId id;
    bool handled = false;
  };
  [[nodiscard]] OverloadResolution resolve_function_call(InternedString name,
                                                          const ast::CallExpr& call,
                                                          Span span);
  enum class CallArgumentCategory { MutableLvalue, ConstLvalue, Prvalue, MoveArg };
  struct CallArgumentInfo {
    CallArgumentCategory category = CallArgumentCategory::Prvalue;
    TypeId type = {};
    bool has_type = false;
    bool is_lambda = false;
    bool unsuffixed_integer = false;
    bool negative_literal = false;
    std::uint64_t integer_magnitude = 0;
    // A bare variant alternative (`Some(x)`, `None`, `Ok(x)`, `Err(x)`) has no type of
    // its own; it is only viable when the parameter is a variant with that alternative.
    InternedString bare_alternative = {};
    std::size_t bare_arity = 0;
  };
  // Parameter shape an overload candidate presents for one argument. `type` is the
  // referent for `ref`/`const ref`/`move` parameters, never the lowered pointer.
  struct OverloadParameter {
    TypeId type = {};
    hir::ParamMode mode = hir::ParamMode::Value;
    bool is_ref = false;
  };
  // Value-category compatibility and mode code for one argument under a parameter mode
  // (0 = by value, 1 = const ref, 2 = ref, 3 = move); nullopt = not viable.
  [[nodiscard]] static std::optional<int> argument_mode_rank(
      CallArgumentCategory category, hir::ParamMode mode);
  // C++ overload-resolution dominance over per-argument (conversion, mode) qualities.
  [[nodiscard]] static bool quality_dominates(
      const std::vector<std::pair<int, int>>& left,
      const std::vector<std::pair<int, int>>& right);
  [[nodiscard]] std::vector<CallArgumentInfo> classify_call_arguments(
      const std::vector<ast::Expr*>& args);
  // Ranks one candidate against the arguments: (exact type match, mode rank) per argument.
  // A nullopt means the candidate is not viable.
  [[nodiscard]] std::optional<std::vector<std::pair<int, int>>> rank_call_arguments(
      const std::vector<CallArgumentInfo>& arguments,
      const std::vector<OverloadParameter>& parameters) const;
  // Whether `function` accepts `args` (arity, default padding, type/mode ranking) without
  // emitting diagnostics. `first_param` skips an implicit receiver. Used to let generic
  // candidates take over when no non-generic candidate can bind the call (S06.3.R01).
  [[nodiscard]] bool function_accepts_arguments(FuncId function,
                                                const std::vector<ast::Expr*>& args,
                                                std::size_t first_param = 0);
  // Shared overload ranking over `call_args` (methods skip the receiver via `first_param`).
  // Returns the unique best candidate; reports no-match/ambiguity and returns nullopt.
  [[nodiscard]] std::optional<FuncId> choose_overload(
      const std::vector<FuncId>& candidates, const std::vector<ast::Expr*>& call_args,
      std::size_t first_param, Span span, std::string_view what);
  struct GenericFuncDecl;
  struct GenericMethodDecl;
  struct GenericDecl {
    const ast::StructDecl* declaration = nullptr;
    std::uint32_t unit = 0;
    std::uint32_t ordinal = 0;
  };
  struct GenericVariantDecl {
    const ast::VariantDecl* declaration = nullptr;
    std::uint32_t unit = 0;
    std::uint32_t ordinal = 0;
  };
  struct GenericUnionDecl {
    const ast::UnionDecl* declaration = nullptr;
    std::uint32_t unit = 0;
    std::uint32_t ordinal = 0;
  };
  struct GenericInterfaceDecl {
    const ast::InterfaceDecl* declaration = nullptr;
    std::uint32_t unit = 0;
    std::uint32_t ordinal = 0;
  };
  [[nodiscard]] std::optional<FuncId> resolve_generic_method(
      TypeId owner, const GenericMethodDecl& generic, const ast::FieldExpr& member,
      const hir::HirPlace& receiver, bool via_pointer, const ast::CallExpr& call, Span span,
      std::vector<HirExprId>& args,
      const std::vector<TypeId>* explicit_types = nullptr, bool is_static = false,
      TypeId expected = TypeId{},
      const std::unordered_map<InternedString, TypeId>* inferred_bindings = nullptr);
  [[nodiscard]] std::optional<FuncId> resolve_generic_call(
      const GenericFuncDecl& generic, InternedString name, const ast::CallExpr& call, Span span,
      std::vector<HirExprId>& args,
      const std::vector<TypeId>* explicit_types = nullptr,
      TypeId expected = TypeId{},
      const std::unordered_map<InternedString, TypeId>* inferred_bindings = nullptr);
  // Converts arguments built before generic inference completed to the instantiated
  // parameter types (for example a function pointer passed to a `delegate` parameter).
  void coerce_generic_call_args(FuncId instance, const ast::CallExpr& call,
                                std::vector<HirExprId>& args,
                                std::size_t ast_arg_offset, Span span);
  // Reports every unsatisfied constraint; returns false when at least one failed.
  // Every type argument must also be storable even when its parameter has no `where`
  // constraint (10 S10.3.R01).
  [[nodiscard]] bool check_type_constraints(
      const std::vector<InternedString>& params,
      const std::vector<ast::ConstraintExpr*>& constraints,
      const std::vector<TypeId>& arguments, Span span,
      std::string_view wrapper_name = {});
  void check_deferred_constraints();
  // A storable type has a value or reference storage mode (is_value | is_reference).
  // Every generic type argument must be storable, so `void` and `Elements<T>` are
  // rejected even without an explicit constraint. Error and unresolved inference types
  // pass: the diagnostic was already reported or the check is deferred.
  [[nodiscard]] bool type_is_storable(TypeId type) const {
    if (!types_.valid(type) || types_.is_error(type) || types_.contains_infer(type)) {
      return true;
    }
    return !types_.is_void(type) && !types_.is_elements(type);
  }
  [[nodiscard]] bool type_copyable(TypeId type,
                                   std::unordered_set<std::uint32_t>& seen) const;
  // A field's copyability for struct/union/variant derivation: a static array field is
  // copied element-wise, unlike a bare array value (S07.4.R01.1).
  [[nodiscard]] bool field_copyable(TypeId type,
                                    std::unordered_set<std::uint32_t>& seen) const;
  // True when the type or any nested field/payload/array leaf declares a user destructor.
  [[nodiscard]] bool type_has_user_destructor(
      TypeId type, std::unordered_set<std::uint32_t>& seen) const;
  // A for-in value binding copies the element (S05.2.R04.4); a move-only element needs
  // `for ref` or `for move`. Reports the error and returns false.
  bool check_for_in_copy(TypeId element, bool by_reference, bool by_move, Span span);
  [[nodiscard]] bool type_movable(TypeId type,
                                  std::unordered_set<std::uint32_t>& seen) const;
  [[nodiscard]] bool type_has_default(TypeId type,
                                      std::unordered_set<std::uint32_t>& seen) const;
  // Zero/default value availability for variant defaults (class/interface/weak null views
  // included, unlike the has_default predicate for `new T`).
  [[nodiscard]] bool type_has_default_value(TypeId type,
                                            std::unordered_set<std::uint32_t>& seen) const;
  [[nodiscard]] bool type_is_pod(TypeId type,
                                 std::unordered_set<std::uint32_t>& seen) const;
  // S10.6.R03 / 16 S16.1.R05: atomic operand predicates. `atomic_scalar` covers the eight
  // 1/2/4/8-byte integer types, bool, and raw pointers; `atomic_integer` excludes bool and
  // pointers. `const T` is not an atomic operand type.
  [[nodiscard]] bool type_atomic_scalar(TypeId type) const;
  [[nodiscard]] bool type_atomic_integer(TypeId type) const;
  // Whether the all-zero byte representation is a valid value of `type` (used for the
  // union zero-value hint). Conservative: unknown/incomplete types return true.
  [[nodiscard]] bool zero_representation_valid(
      TypeId type, std::unordered_set<std::uint32_t>& seen) const;
  [[nodiscard]] bool type_nothrow_moveable(
      TypeId type, std::unordered_set<std::uint32_t>& seen) const;
  [[nodiscard]] bool type_nothrow_default(
      TypeId type, std::unordered_set<std::uint32_t>& seen) const;
  [[nodiscard]] bool type_nothrow_assignable(
      TypeId type, std::unordered_set<std::uint32_t>& seen) const;
  // Recursive `Self` handling for interface signatures/default bodies (S09.4.R07.7,
  // S10.7.R03): detect `Self` at any nesting depth and substitute the implementer type.
  [[nodiscard]] bool type_mentions_self(TypeId type) const;
  [[nodiscard]] bool type_mentions_self_impl(
      TypeId type, std::unordered_set<std::uint32_t>& seen) const;
  [[nodiscard]] TypeId substitute_self_type(TypeId type, TypeId concrete);
  [[nodiscard]] TypeId option_variant_type(TypeId element, Span span);
  // Rejects statically-known null in Option<nullable-handle>.Some(null) (S14.1.R01.5).
  [[nodiscard]] bool validate_niche_option_some(TypeId variant_type,
                                                std::uint32_t alternative,
                                                const std::vector<HirExprId>& args,
                                                Span span);
  [[nodiscard]] TypeId result_variant_type(TypeId ok, TypeId error, Span span);
  [[nodiscard]] bool type_sendable(TypeId type,
                                   std::unordered_set<std::uint32_t>& seen) const;
  [[nodiscard]] bool type_shareable(TypeId type,
                                    std::unordered_set<std::uint32_t>& seen) const;
  [[nodiscard]] bool shared_class_shareable(TypeId type) const;
  [[nodiscard]] bool shared_class_const_shareable(TypeId type) const;
  void note_shared_field_access(TypeId owner, std::uint32_t field_index,
                                const hir::HirPlace& base, Span span);
  void note_shared_ref_escape(const hir::HirPlace& place, Span span);
  void note_shared_this_escape(Span span);
  struct ManifestConstant {
    TypeId type;
    enum class Kind { Integer, Float, Bool, String, Null, Function } kind = Kind::Integer;
    std::int64_t integer = 0;
    int bits = 32;
    bool is_unsigned = false;
    double floating = 0.0;
    const ast::Expr* literal = nullptr;
  };
  struct PendingEnum {
    const ast::EnumDecl* declaration = nullptr;
    std::uint32_t unit = 0;
  };
  std::unordered_map<std::uint32_t, PendingEnum> pending_enums_;
  std::unordered_set<std::uint32_t> resolving_enums_;
  // Variants evaluated so far for enums currently being resolved, for same-enum
  // forward references (`enum E { A = 1, B = A + 1 }` and `E.A`).
  std::vector<std::pair<TypeId, std::unordered_map<std::string, std::int64_t>>>
      active_enum_scopes_;
  std::unordered_set<std::string> reported_unknown_types_;
  struct PendingUnionZeroHint {
    TypeId type;
    Span span;
  };
  std::vector<PendingUnionZeroHint> pending_union_zero_hints_;
  // Unit-level constants keyed by their source name; entries are unit-scoped and only
  // visible through a `use` edge (S15.3.R04).
  struct ManifestSymbol {
    ManifestConstant constant;
    std::uint32_t unit = 0;
    ast::Visibility visibility = ast::Visibility::None;
  };
  std::unordered_map<InternedString, std::vector<ManifestSymbol>> manifest_symbols_;
  std::unordered_set<const ast::GlobalConstDecl*> predeclared_consts_;
  // Set when eval_manifest reported a specific constant-expression error, so callers do not
  // add a generic "must be a compile-time constant" diagnostic on top.
  bool manifest_error_reported_ = false;
  [[nodiscard]] std::optional<ManifestConstant> find_manifest(InternedString name, Span span,
                                                             bool report_ambiguous = true);
  [[nodiscard]] std::optional<ManifestConstant> find_manifest_in_unit(
      std::uint32_t unit, InternedString name);
  [[nodiscard]] bool unit_uses_comptime() const;
  [[nodiscard]] std::optional<TypeId> comptime_enum_type(std::string_view name);
  [[nodiscard]] std::optional<ManifestConstant> comptime_constant(InternedString name);
  [[nodiscard]] std::optional<std::string> define_name_arg(const ast::Expr& expr);
  [[nodiscard]] std::optional<HirExprId> build_define_call(const ast::CallExpr& call);
  [[nodiscard]] std::optional<ManifestConstant> eval_define_call(const ast::CallExpr& call);
  [[nodiscard]] std::optional<ManifestConstant> eval_manifest(const ast::Expr& expr);
  void complete_pending_enums();
  void ensure_enum_variants(TypeId type);
  void check_union_zero_hints();
  [[nodiscard]] HirExprId build_manifest_value(const ManifestConstant& value, Span span);
  // Value parameters of the generic instance being lowered (`<N: isize>`), consulted by
  // eval_manifest before named constants.
  std::unordered_map<InternedString, std::int64_t> value_bindings_;
  [[nodiscard]] TypeId instantiate_generic_class(
      const GenericDecl& generic, const std::vector<TypeId>& arguments,
      const std::vector<std::int64_t>& value_arguments,
                                                 Span span);
  [[nodiscard]] TypeId instantiate_generic_variant(
      const GenericVariantDecl& generic, const std::vector<TypeId>& arguments, Span span);
  [[nodiscard]] TypeId instantiate_generic_union(
      const GenericUnionDecl& generic, const std::vector<TypeId>& arguments,
      const std::vector<std::int64_t>& value_arguments, Span span);
  [[nodiscard]] std::optional<TypeId> find_type(std::string_view name, Span span);
  [[nodiscard]] std::optional<TypeId> peek_type(std::string_view name);
  [[nodiscard]] std::optional<TypeId> named_builtin_type(std::string_view name);
  // The prelude `String` declaration, once `declare_struct_names` has seen it. This is type
  // identity only: layout and behavior belong to the library (S13.4.R02.1/2).
  TypeId string_type_{};
  Span string_decl_span_{};
  [[nodiscard]] bool is_string_type(TypeId type) const {
    return types_.valid(type) && types_.unqualified(type) == string_type_;
  }
  // Resolves the prelude literal factory / f-string helpers once; diagnoses a malformed
  // prelude contract on first use.
  void resolve_string_contract();
  bool string_contract_resolved_ = false;
  FuncId string_factory_{};
  FuncId string_format_int_{};
  FuncId string_format_uint_{};
  FuncId string_from_cstr_{};
  FuncId string_format_float_{};
  FuncId string_format_float32_{};
  FuncId string_pad_{};
  // Invokes one of the prelude String formatting contract functions, adapting arguments.
  [[nodiscard]] HirExprId call_string_helper(FuncId callee, Span span,
                                             std::vector<HirExprId> args);
  // The prelude IFormattable interface (std.core.fmt), or invalid when unavailable.
  TypeId formattable_interface_{};
  [[nodiscard]] bool is_formattable_builtin(TypeId type) const;
  [[nodiscard]] HirExprId build_builtin_to_string(HirExprId value, Span span);
  [[nodiscard]] HirExprId build_enum_to_string(HirExprId value, TypeId enum_type, Span span);
  [[nodiscard]] HirExprId build_enum_parse(TypeId enum_type, HirExprId text, Span span);
  [[nodiscard]] HirExprId build_variant_to_string(HirExprId value, TypeId variant_type,
                                                  Span span);
  [[nodiscard]] HirExprId build_array_to_string(HirExprId value, TypeId array_type, Span span);
  [[nodiscard]] bool is_formattable_pointer(TypeId type) const;
  [[nodiscard]] HirExprId build_pointer_to_string(HirExprId value, TypeId pointer_type,
                                                  Span span);
  std::unordered_map<std::uint32_t, FuncId> array_formatter_helpers_;
  // Compiler intrinsic equality/hash protocol conformances (std.interfaces.IEqual,
  // std.hash.IHash) for builtin scalars, bool, enum, and String; and lowering of
  // `equals`/`hash` calls on intrinsic builtin receivers inside generic bodies.
  [[nodiscard]] bool intrinsic_protocol_conforms(TypeId type, TypeId interface_type) const;
  [[nodiscard]] bool build_builtin_protocol_call(const ast::CallExpr& call,
                                                 const ast::FieldExpr& member,
                                                 const hir::HirPlace& receiver,
                                                 TypeId receiver_type, Span span,
                                                 HirExprId* result);
  [[nodiscard]] HirExprId build_formattable_to_string(HirExprId value, TypeId type,
                                                      Span span);
  [[nodiscard]] HirExprId call_formattable_method(HirExprId value, TypeId base, FuncId method,
                                                  Span span);
  [[nodiscard]] HirExprId build_string_literal(std::string_view bytes, Span span);
  [[nodiscard]] std::optional<FuncId> string_static_method(std::string_view name);
  // Type of a `sizeof`/`alignof` expression operand, resolved as a type name or as a value.
  [[nodiscard]] std::optional<TypeId> sizeof_operand_type(const ast::Expr& expr);
  // Language-provided error classes (`IndexException`, `InvalidOperationException`, ...).
  [[nodiscard]] std::optional<TypeId> builtin_exception_class(std::string_view name) const;
  // Synthesizes a zero-argument constructor for a fieldless builtin error class.
  [[nodiscard]] FuncId ensure_default_constructor(TypeId class_type, Span span,
                                                 bool implicit = false);
  // The zero-argument constructor used to default-construct a value: a user constructor, a
  // synthesized default-member-initializer constructor, or an on-demand implicit constructor
  // that constructs fields with constructors (C++ semantics).
  [[nodiscard]] std::optional<FuncId> default_constructor_for(TypeId type, Span span);
  [[nodiscard]] bool type_needs_default_construction(TypeId type,
                                                     std::unordered_set<std::uint32_t>& seen);
  // Synthesized implicit default constructors are not user constructors: aggregate/`S(...)`
  // construction must not see them.
  std::unordered_map<std::uint32_t, FuncId> implicit_default_ctors_;
  std::unordered_set<std::uint32_t> implicit_ctor_ids_;
  std::unordered_set<std::uint32_t> synthesizing_default_ctors_;
  [[nodiscard]] bool can_see(std::uint32_t unit, ast::Visibility visibility) const;
  [[nodiscard]] bool can_see_from(std::uint32_t consumer, std::uint32_t unit,
                                  ast::Visibility visibility) const;
  // Signature closure (S15.4.R02): a type directly referenced by a used unit's public
  // signature is visible to the consumer even without `use` on the declaring unit.
  [[nodiscard]] bool closure_visible(std::uint32_t consumer, std::uint32_t provider,
                                     std::string_view name) const;
  void collect_signature_closure();
  void check_public_evidence_visibility();
  std::unordered_map<std::uint32_t, std::unordered_set<std::string>> signature_exports_;
  // `align(N)` is evaluated in the current manifest scope: literal/constant expressions and,
  // inside a generic instantiation, the instance's value parameters (02 S02.6.R01.7).
  struct ResolvedLayout {
    bool packed = false;
    std::uint32_t align = 0;
  };
  [[nodiscard]] std::optional<ResolvedLayout> resolve_layout(const ast::LayoutSpec& layout,
                                                             Span span);
  // True when some bit patterns of the type are not valid values (S03.4.R02).
  bool validate_layout(const std::vector<StructFieldSpec>& fields, ResolvedLayout layout,
                       Span span);
  // `packed_safe(T)` (S02.6.R03): scalars, enums, pointers, static arrays and POD aggregates
  // without lifecycle hooks or managed fields. Conservative: incomplete/unknown types are not
  // packed-safe.
  [[nodiscard]] bool packed_safe(TypeId type) const;
  // A non-packed union may hold an over-aligned POD member (the union's own alignment absorbs
  // it); `packed` unions still require packed_safe.
  [[nodiscard]] bool union_member_safe(TypeId type) const;
  [[nodiscard]] bool packed_safe_impl(TypeId type, bool allow_explicit_align) const;
  // Rejects fields that cannot be packed: every field of a `packed` struct and every field of a
  // union (S02.6.R03.1, 03 S03.4).
  void validate_packed_fields(const std::vector<StructFieldSpec>& fields, bool packed,
                              bool is_union, Span span);
  // A member of `union { ... };` promoted into the enclosing struct/union (03 S03.4.R05).
  // `path` is the chain of field indices from the container to the member.
  struct PromotedField {
    std::string name;
    std::vector<std::uint32_t> path;
    TypeId type = TypeId{};
    bool is_private = false;
  };
  std::unordered_map<std::uint32_t, std::vector<PromotedField>> promoted_fields_;
  // Builds the hidden union type for one anonymous union; `promoted` receives entries whose
  // paths start at the union's own members.
  [[nodiscard]] TypeId build_anonymous_union_type(const ast::FieldDecl& declaration,
                                                  std::string_view display,
                                                  std::vector<PromotedField>& promoted);
  // Records the container's promoted names and diagnoses collisions with its own fields.
  void register_promoted_fields(TypeId container,
                                const std::vector<StructFieldSpec>& fields,
                                std::vector<PromotedField> promoted, std::string_view name,
                                Span span);
  std::uint64_t anonymous_union_counter_ = 0;
  [[nodiscard]] std::optional<PromotedField> find_promoted_field(
      TypeId type, std::string_view name) const;
  [[nodiscard]] std::optional<std::uint64_t> promoted_field_offset(
      TypeId container, const PromotedField& promoted) const;
  // Appends the field projections that reach a promoted member; enforces the member's
  // privacy against the current method owner.
  void append_promoted_field(hir::HirPlace& place, TypeId container,
                             const PromotedField& promoted, Span span);
  // A member promoted by an explicit `promote` declaration (03 S03.2.R03).
  struct PromoteMember {
    InternedString name;
    InternedString field;              // the promote clause's field
    std::uint32_t field_index = 0;     // container field index
    bool via_pointer = false;          // `unsafe promote *p`
    bool is_field = false;
    std::uint32_t source_field_index = 0;
    TypeId source_type = TypeId{};     // field type (pointee for pointers)
    Span span;
  };
  struct PromoteCandidate {
    InternedString name;
    bool is_field = false;
    std::uint32_t field_index = 0;
    TypeId type = TypeId{};
  };
  std::unordered_map<std::uint32_t, std::vector<PromoteMember>> promote_members_;
  std::unordered_set<std::uint32_t> promotes_declared_;
  struct PendingPromote {
    TypeId type = TypeId{};
    const ast::StructDecl* declaration = nullptr;
    std::uint32_t unit = 0;
  };
  std::vector<PendingPromote> pending_promotes_;
  bool promote_pass_ready_ = false;
  // Builds/validates the promote tables for declared (non-generic) types and for generic
  // instances created before this pass; later instances build theirs at instantiation.
  void declare_promotes();
  void declare_promotes_for(TypeId container, const ast::StructDecl* declaration,
                            std::uint32_t unit);
  [[nodiscard]] std::optional<PromoteMember> find_promote_member(
      TypeId type, std::string_view name) const;
  // Declaring unit/effective visibility of a source type, or nullopt for builtins. Used
  // to cap a promoted member by the field type's effective visibility.
  [[nodiscard]] std::optional<std::pair<std::uint32_t, ast::Visibility>>
  type_visibility(TypeId type) const;
  [[nodiscard]] bool promoted_member_visible(const PromoteMember& member) const;
  // Appends the field projections that reach a promoted field (`w.field.x`).
  void append_promote_member_place(hir::HirPlace& place, TypeId container,
                                   const PromoteMember& member, Span span);
  // Enumerates the promotable own members of a source type: public instance methods, plus
  // public fields when `include_fields` is set.
  [[nodiscard]] std::vector<PromoteCandidate> promote_candidates(
      TypeId source_type, bool include_fields);
  [[nodiscard]] const ast::StructDecl* struct_decl_for(TypeId type) const;
  [[nodiscard]] bool container_has_own_or_interface_member(
      TypeId container, std::string_view name);
  [[nodiscard]] bool container_has_extension(TypeId container, std::string_view name);
  // Any declaration on the container, regardless of the current unit's `use` visibility;
  // used by the promote declaration to reject every extension name collision.
  [[nodiscard]] bool container_has_any_extension(TypeId container,
                                                 std::string_view name);
  [[nodiscard]] bool container_has_member(TypeId container,
                                          std::string_view name);
  // `packed_safe` consults hook IDs that only exist after `declare_functions()`, so packed
  // structs and unions are validated in this deferred pass instead of at body completion.
  void validate_pending_packed_fields();
  // True when a field of this type can be laid out by value (indirection does not need the
  // pointee's layout).
  [[nodiscard]] bool storage_type_complete(TypeId type) const;
  // Named aggregates registered as incomplete placeholders, completed after all type names
  // (including variants) are known.
  struct PendingAggregate {
    const ast::StructDecl* declaration = nullptr;
    std::uint32_t unit = 0;
    TypeId type = {};
  };
  // Unions are named before struct/class bodies and completed afterwards, so their fields can
  // name aggregates declared in the same unit.
  struct PendingUnion {
    const ast::UnionDecl* declaration = nullptr;
    std::uint32_t unit = 0;
    TypeId type = {};
  };
  // Deferred `packed_safe` checks (see validate_pending_packed_fields).
  struct PendingPackedCheck {
    TypeId type = {};
    Span span;
    bool packed = false;
    bool is_union = false;
  };
  std::vector<PendingPackedCheck> pending_packed_checks_;
  std::size_t validated_packed_checks_ = 0;
  void complete_union_body(const PendingUnion& entry);
  void complete_struct_body(const PendingAggregate& entry);
  // Checks the public instance surface of a `const class` / `const struct` (decision 109).
  void check_const_decl(const ast::StructDecl& declaration);
  struct PendingVariant {
    const ast::VariantDecl* declaration = nullptr;
    std::uint32_t unit = 0;
    TypeId type = {};
  };
  void complete_variant_body(const PendingVariant& entry);
  // Whether every stored type in the declaration is laid out already (no pending aggregate
  // dependency). Used to order aggregate completion without diagnostics.
  [[nodiscard]] bool aggregate_layout_ready(const std::vector<const ast::TypeExpr*>& types,
                                            const std::unordered_set<std::uint32_t>& pending);
  [[nodiscard]] bool type_expr_layout_ready(const ast::TypeExpr* type,
                                            const std::unordered_set<std::uint32_t>& pending);
  [[nodiscard]] bool type_expr_layout_ready(
      const ast::TypeExpr* type, const std::unordered_set<std::uint32_t>& pending,
      int depth);
  struct InterfaceSig;
  [[nodiscard]] const std::vector<InterfaceSig>* interface_signatures(TypeId interface_type);
  // Builds one concrete->interface method table from the registered method ids.
  void append_conformance(TypeId concrete, TypeId interface_type);
  // Synthesizes default interface methods for a generic instance (per-instance conformance).
  // `source_unit`/`source_visibility` carry extension-evidence provenance; the default
  // 0xFFFFFFFFu marks an intrinsic conformance whose defaults are always visible.
  void synthesize_interface_defaults(TypeId instance,
                                     const std::vector<TypeId>& interfaces,
                                     std::uint32_t source_unit = 0xFFFFFFFFu,
                                     ast::Visibility source_visibility =
                                         ast::Visibility::Public);
  // Synthesizes static defaults for a concrete type (non-generic path).
  void synthesize_static_interface_defaults(TypeId instance,
                                            const std::vector<TypeId>& interfaces,
                                            std::uint32_t source_unit = 0xFFFFFFFFu,
                                            ast::Visibility source_visibility =
                                                ast::Visibility::Public);
  // Stable synthetic FuncDecl for an interface static default, used by generic
  // static-default instantiation.
  [[nodiscard]] const ast::FuncDecl* synthetic_interface_func(
      const ast::InterfaceMethodDecl& method);
  // Synthesizes an interface-scoped static default for `I.f()` (Self-free only).
  [[nodiscard]] std::optional<FuncId> synthesize_static_interface_default(
      TypeId interface_type, const InterfaceSig& signature);
  [[nodiscard]] const std::vector<InterfaceSig>* dispatchable_signatures(
      TypeId interface_type);
  // Two interface members are the same declaration when name, staticness, parameter
  // types/modes, return type, and ref/const qualifiers all match (S09.3.R02.11).
  [[nodiscard]] bool same_interface_signature(const InterfaceSig& left,
                                               const InterfaceSig& right) const;
  [[nodiscard]] bool same_interface_constraints(const InterfaceSig& left,
                                                 const InterfaceSig& right) const;
  // Concrete member satisfying one interface signature, matched by full signature among the
  // same-name overloads of `concrete`. Extension methods never satisfy an interface.
  [[nodiscard]] std::optional<FuncId> find_interface_implementation(
      TypeId concrete, const InterfaceSig& signature);
  // Selects the interface signature for a dynamic call from the same-name candidates.
  [[nodiscard]] std::optional<std::size_t> choose_interface_signature(
      const std::vector<InterfaceSig>& signatures,
      const std::vector<std::size_t>& candidates,
      const std::vector<ast::Expr*>& call_args, Span span);
  // True when every `where` constraint of the interface method declaration holds for the
  // interface instance's type arguments (used to order same-signature where-overloaded
  // default methods on a dynamic interface value).
  [[nodiscard]] bool interface_signature_constraints_hold(TypeId interface_type,
                                                          const InterfaceSig& signature);
  void collect_supers(TypeId interface_type, std::vector<TypeId>& out) const;
  void validate_interface_hierarchy();
  [[nodiscard]] bool requires_unsafe_read(TypeId type) const;
  [[nodiscard]] bool is_throwable(TypeId type) const;
  [[nodiscard]] std::optional<std::uint32_t> variant_alt(TypeId type,
                                                        std::string_view name) const;
  struct ExtensionEvidence {
    TypeId target = {};
    TypeId interface_type = {};
    std::vector<TypeId> conformed;  // interface_type plus its interface supers
    std::uint32_t unit = 0;
    ast::Visibility visibility = ast::Visibility::None;
    Span span;
    bool valid = true;
    bool skip_merge = false;
    bool validated = false;
  };
  [[nodiscard]] bool class_conforms(TypeId concrete, TypeId interface_type) const;
  [[nodiscard]] bool is_formattable_interface(TypeId interface_type) const {
    return formattable_interface_.valid() &&
           types_.unqualified(interface_type) == formattable_interface_;
  }
  [[nodiscard]] bool class_conforms_from(std::uint32_t consumer, TypeId concrete,
                                         TypeId interface_type) const;
  [[nodiscard]] std::vector<TypeId> visible_conformed_interfaces_from(
      TypeId concrete, std::uint32_t consumer) const;
  [[nodiscard]] std::vector<TypeId> visible_conformed_interfaces(TypeId concrete) const;
  // Compiler-recognized standard contracts (std.borrow / std.cursors).
  [[nodiscard]] bool interface_is_std(TypeId interface_type, std::string_view unit_name,
                                      std::string_view name) const;
  [[nodiscard]] bool type_conforms_std(TypeId type, std::string_view unit_name,
                                       std::string_view name) const;
  [[nodiscard]] bool is_borrow_managed(TypeId type) const;
  [[nodiscard]] bool is_borrow_guarded(TypeId type) const;
  [[nodiscard]] bool is_guarded_cursor(TypeId type) const;
  [[nodiscard]] std::uint32_t conformance_consumer_unit() const;
  // Library of the declaration owning `type` (generic instances use their template's
  // unit; builtin/prelude types without a unit belong to the standard side, "std").
  [[nodiscard]] std::string type_library(TypeId type) const;
  // Reports the sealed-family constraint for `concrete` conforming to `interface_type`
  // at `span`; returns true when a sealed interface in the chain is from another library.
  bool check_sealed_conformance(TypeId concrete, TypeId interface_type, Span span,
                                std::unordered_set<std::uint32_t>* reported);
  // Returns true when both evidence declarations can be visible to some loaded unit.
  [[nodiscard]] bool evidence_visibility_overlaps(const ExtensionEvidence& left,
                                                  const ExtensionEvidence& right) const;
  [[nodiscard]] std::optional<std::string> hidden_evidence_hint(
      TypeId concrete, TypeId interface_type, std::uint32_t consumer) const;
  void collect_extension_conformance(const ast::ExtendDecl* declaration,
                                     std::uint32_t unit);
  void finalize_extension_evidence_declarations();
  void validate_remaining_extension_evidence();
  void check_union_field_read(const hir::HirPlace& place, Span span);
  void check_union_field_write(const hir::HirPlace& place, Span span);

  [[nodiscard]] static ast::Visibility effective_visibility(ast::Visibility visibility) {
    return visibility == ast::Visibility::None ? ast::Visibility::Internal : visibility;
  }
  [[nodiscard]] std::string type_key(std::uint32_t unit, std::string_view name,
                                     ast::Visibility visibility) const;

  void error(Span span, DiagId id, std::string message,
             std::vector<std::string> notes = {});
  void hint(Span span, DiagId id, std::string message);
  // S02.2.R06.2: hint (not an error) when a single by-value static-array copy exceeds
  // 256 bytes, so a large array is passed by reference or copied with std.mem.
  void check_large_array_copy(TypeId type, Span span);
  // Queues the body of a generic-extension method the first time a call resolves it.
  void activate_extension_method(FuncId id);
  [[nodiscard]] std::string type_name(TypeId type) const;

  std::vector<const ast::Program*> programs_;
  std::vector<std::vector<std::size_t>> uses_;
  // Entry unit for the unit initialization order (the last loaded unit by default).
  std::uint32_t entry_unit_ = 0;
  FuncId entry_main_;
  std::uint32_t current_unit_ = 0;
  std::unordered_map<InternedString, std::vector<FunctionSymbol>> function_symbols_;
  // Interfaces declared `sealed` (S09.3.R01.6), keyed by TypeId value.
  std::unordered_set<std::uint32_t> sealed_interfaces_;
  // Scoped payload ref bindings: local -> (scrutinee place, expected alternative). Every
  // use re-checks the active tag (S03.5.R05/R06).
  std::unordered_map<std::uint32_t, std::pair<hir::HirPlace, std::uint32_t>>
      checked_ref_bindings_;
  // `para` capture tracking (S16): locals resolved while a section is built, plus `this`.
  bool single_threaded_ = false;
  mutable std::unordered_set<std::uint32_t>* active_captures_ = nullptr;
  mutable std::size_t capture_boundary_ = 0;
  mutable bool captured_this_ = false;
  struct PendingParaCapture {
    Span span;
    std::vector<TypeId> local_types;
    std::vector<InternedString> local_names;
    std::vector<bool> local_is_ref;
    bool captured_this = false;
    TypeId this_type;
  };
  std::vector<PendingParaCapture> pending_para_captures_;
  struct ParaCaptureSource {
    enum class Kind : std::uint8_t { Outer, LoopValue, LoopIndex } kind = Kind::Outer;
    LocalId outer;
  };
  struct ParaLiftedSection {
    FuncId function;
    TypeId env_type;
    TypeId result_type;  // valid for expression sections
    std::vector<ParaCaptureSource> capture_sources;  // capture fields, in env field order
    bool has_result_pointer = false;      // expression sections add a final T* env field
  };
  struct ParaExtraCapture {
    InternedString name;
    TypeId type;
    bool is_const = false;
    bool is_ref = false;
  };
  struct ParaForContext {
    LocalId list;
    const ast::ForInStmt* loop = nullptr;
    std::optional<ParaLiftedSection> lifted;
    bool value_form = false;
    bool parallel = true;
    bool append_result = false;
    LocalId result_local;
    LocalId position_local;
    TypeId element_type;
    TypeId result_type;
    TypeId expected_element;
  };
  std::optional<ParaForContext> para_for_ctx_;
  // HIR nodes lowered from `para` syntax, regardless of whether the target lowers `para`
  // in parallel or sequentially. Unit-init validation uses these to reject `para` in
  // initializer call graphs on every target.
  std::unordered_set<std::uint32_t> parallel_exprs_;
  std::unordered_set<std::uint32_t> parallel_stmts_;
  [[nodiscard]] bool parallel_para_enabled() const;
  [[nodiscard]] bool para_section_diverges(const ast::ParaSectionAst& section) const;
  struct ParaElementResolution {
    TypeId element;
  };
  // Resolve the common element type of a `para` expression (S16.2.R01.5 / S02.3.R10):
  // expected array element first, else the common type of all non-diverging section values.
  // When no section type could be inferred ahead of lowering, `element` stays invalid and
  // the caller probes the first non-diverging section by lowering it without an expected
  // type.
  [[nodiscard]] bool resolve_para_expression_element(const ast::ParaExpr& para,
                                                     TypeId expected, Span span,
                                                     ParaElementResolution& out);
  [[nodiscard]] std::optional<ParaLiftedSection> lift_para_section(
      const ast::BlockStmt* block, const ast::Expr* value, TypeId expected, Span span,
      const std::vector<ParaExtraCapture>& extras = {}, bool para_for_result = false,
      bool task_boundary = true, bool force_expression = false);
  void build_para_for_body(const ast::ForInStmt& for_in, LocalId value_local,
                           LocalId index_local, Span span, hir::HirBlock& body_block);
  [[nodiscard]] HirStmtId build_parallel_para_statement(const ast::ParaStmt& para, Span span);
  [[nodiscard]] HirExprId build_parallel_para_expression(const ast::ParaExpr& para,
                                                         TypeId expected, Span span);
  [[nodiscard]] HirExprId build_parallel_para_for_expression(const ast::ForInStmt& loop,
                                                              TypeId expected, Span span);
  [[nodiscard]] HirExprId make_para_for_new_array(HirExprId length, Span span);
  [[nodiscard]] HirStmtId para_for_alloc_statement(HirExprId length, Span span);
  [[nodiscard]] std::vector<HirStmtId> para_for_length_setup(
      std::uint64_t constant_length, bool has_constant_length, LocalId length_local,
      HirExprId stride, bool has_step, Span span, HirExprId& out_length,
      LocalId& out_stride_local);
  struct ParaCaptureList {
    std::vector<HirExprId> values;
    std::vector<bool> moves;
    std::vector<FuncId> hooks;
  };
  [[nodiscard]] ParaCaptureList para_capture_values(
      const ParaLiftedSection& section, Span span);
  void append_para_capture(ParaCaptureList& out, LocalId local, Span span);
  LocalId add_para_delegate(const ParaLiftedSection& section,
                            ParaCaptureList captures, Span span);
  LocalId add_para_handle(Span span);
  void validate_para_captures();
  // Records the captures of the current `para` section for validate_para_captures(), which
  // runs after shared class capabilities are final, and resets the tracking state.
  void check_para_captures(Span span);
  // Rejects a mutating or borrowing use of a local declared outside the current `para`
  // section: captures are by value, so there is no implicit borrow capture (S16.1.R06.2).
  // `action` completes "cannot <action> an enclosing local".
  void check_para_place_use(const hir::HirPlace& place, Span span, const char* action);
  // Condition lowering for `v is Some(x)` / `o is C c` (S05.2): tests the tag or dynamic
  // type, registers the bindings in the current scope, and yields the declarations that
  // introduce them inside the then-branch plus the releases that end their lifetime.
  struct IsPatternCondition {
    HirExprId condition;
    std::vector<HirStmtId> then_prefix;
    std::vector<HirStmtId> then_release;
    std::vector<LocalId> binding_locals;
  };
  [[nodiscard]] bool build_is_pattern_condition(const ast::IsExpr& is_expr, Span span,
                                                IsPatternCondition& out);
  // `if v is Some(x) { ... }` / `if o is C c { ... }` (S05.2): tests the tag or dynamic
  // type and binds the payload / narrowed view inside the then-branch only.
  HirStmtId build_is_pattern_if(const ast::IfStmt& statement);
  // C ABI compatibility (S17.1.R03/S17.2.R01): scalars, pointers, enums, POD structs and
  // unions (no managed fields, no manual lifecycle hooks), and fixed arrays of those.
  [[nodiscard]] bool c_abi_compatible(TypeId type) const;
  // True when a type rejected by c_abi_compatible() contains a safe function pointer
  // (C ABI function pointers must be written `unsafe (...)`; S17.3.R01.8).
  [[nodiscard]] bool type_contains_safe_function_pointer(TypeId type) const;
  // True when `from -> to` removes a `const` qualifier at a pointer/array element level.
  [[nodiscard]] bool const_qualifier_removed(TypeId from, TypeId to) const;
  [[nodiscard]] bool cast_removes_const(TypeId from, TypeId to) const;
  // Full unit names (`a.b`) to their program index, for qualified names.
  std::unordered_map<std::string, std::uint32_t> unit_by_name_;
  // Per-unit explicit `use ... as alias;` bindings (alias -> canonical unit name) and
  // directly imported canonical names (including the current unit itself) used by the
  // strict suffix qualification rule (S15.3.R03).
  std::vector<std::vector<std::pair<std::string, std::string>>> unit_aliases_;
  std::vector<std::vector<std::string>> imported_unit_names_;
  // Resolves `a.b.f` / `a.b.T` to symbols in the target unit (S15.3.R03): public symbols
  // are visible everywhere, internal ones only within the same library; private units and
  // private symbols are never reachable. Same-name declarations in the unit form an
  // overload set.
  [[nodiscard]] std::vector<FuncId> find_qualified_functions(
      std::uint32_t unit, InternedString name);
  std::unordered_map<InternedString, std::vector<TypeSymbol>> type_symbols_;
  const SourceManager& sources_;
  StringInterner& interner_;
  TypeTable& types_;
  DiagnosticSink& diag_;

  hir::HirUnit unit_;
  std::unordered_map<InternedString, LocalId> scope_;
  // Local count at each active lexical scope entry; a duplicate declaration is only an error
  // when the previous binding belongs to the same scope (ids at or after the mark).
  std::vector<std::uint32_t> scope_marks_;
  // Names declared in each active lexical scope (parallel to scope_marks_).
  std::vector<std::unordered_set<InternedString>> scope_declared_;
  // Locals definitely initialized on every path reaching the current point.
  std::unordered_set<std::uint32_t> initialized_locals_;
  // Set when the current path ends in return/throw/break/continue.
  bool flow_terminated_ = false;
  const TargetInfo* comptime_target_ = nullptr;
  const BuildConfig* comptime_build_ = nullptr;
  const std::map<std::string, std::string>* comptime_defines_ = nullptr;
  std::unordered_map<std::string, TypeId> comptime_enum_types_;
  std::unordered_set<std::string> moved_places_;
  std::vector<LocalBorrow> active_local_borrows_;
  std::unordered_map<std::uint32_t, LocalId> local_ref_roots_;
  int resolve_place_depth_ = 0;
  bool place_depth_reported_ = false;
  std::size_t generic_instantiation_count_ = 0;
  bool generic_limit_reported_ = false;
  // Bounds total generic instantiations (recursive generic definitions can branch
  // exponentially within the depth limit); reports once and returns false at the cap.
  bool reserve_generic_instantiation(Span span);
  std::unordered_map<std::uint32_t, std::uint32_t> local_control_depth_;
  std::uint32_t control_depth_ = 0;
  int move_barrier_depth_ = 0;
  // >0 while building a try body whose catches cover Exception, so
  // exceptions cannot escape the region (S07.4.R02.7 guard relaxation).
  int exhaustive_try_depth_ = 0;
  bool allow_moved_place_ = false;
  // Per-function locals that are user-visible names but not assignable (for-in indices,
  // S05.2.R04.9). Keyed by function because LocalId is per function.
  std::unordered_map<std::uint32_t, std::unordered_set<std::uint32_t>> readonly_locals_;
  [[nodiscard]] std::string place_key(const hir::HirPlace& place) const;
  [[nodiscard]] bool place_has_dynamic_projection(const hir::HirPlace& place) const;
  [[nodiscard]] bool constant_index_value(HirExprId id, std::uint64_t& out) const;
  [[nodiscard]] bool place_is_moved(const std::string& key) const;
  void mark_place_moved(const std::string& key);
  void clear_moved_place(const std::string& key);
  void check_moved_place(const hir::HirPlace& place, Span span);
  // `ref` (non-move) parameters must be reinitialized before every return/throw (S07.4.R02.7).
  void check_ref_params_reinitialized(Span span);
  // A potentially throwing operation while a `ref` parameter is moved-out would unwind with
  // the caller's object left moved; require reinitialization or `unsafe` (S07.4.R02.7).
  void check_ref_params_before_throw(Span span, bool may_throw);
  [[nodiscard]] bool function_may_throw(FuncId callee) const;
  hir::HirFunction* current_ = nullptr;
  FuncId current_func_id_;
  TypeId current_method_owner_;
  LocalId current_this_;
  bool current_method_is_const_ = false;
  bool current_method_is_static_ = false;
  bool current_is_lambda_ = false;
  // Visible local names of each enclosing function while a lambda body is being built.
  std::vector<std::unordered_set<InternedString>> lambda_enclosing_scopes_;
  int lock_depth_ = 0;
  struct SharedClassState {
    bool shareable_violation = false;
    bool const_violation = false;
    bool ctor_escape = false;
    bool shareable = false;
    bool const_shareable = false;
    struct PublicFieldCheck {
      TypeId type;
      Span span;
      bool is_const = false;
    };
    std::vector<PublicFieldCheck> public_fields;
  };
  std::unordered_map<std::uint32_t, SharedClassState> shared_classes_;
  bool shared_capabilities_final_ = false;
  struct DeferredConstraint {
    Span span;
    TypeId argument;
    InternedString param;
    const ast::ConstraintExpr* constraint = nullptr;
    std::vector<std::string> notes;
    std::unordered_map<InternedString, TypeId> type_bindings;
    std::unordered_map<InternedString, std::int64_t> value_bindings;
    std::uint32_t consumer_unit = 0;
    std::uint32_t evaluation_unit = 0;
  };
  std::vector<DeferredConstraint> deferred_constraints_;
  // Constraints encountered while an argument type still contains inference variables;
  // substituted and moved to deferred_constraints_ when the root frame resolves.
  std::vector<DeferredConstraint> inference_constraints_;
  // Constructors write into the object under construction, not into caller storage.
  std::unordered_set<std::uint32_t> constructor_functions_;
  std::unordered_map<std::uint32_t, std::uint32_t> ctor_delegate_targets_;
  int loop_depth_ = 0;
  int block_depth_ = 0;
  std::unordered_map<std::uint32_t, int> local_block_depth_;
  // `para` sections lower sequentially today, but S16.2.R01.3 still forbids control flow
  // from leaving a section: `return` is rejected while a section is being built, and
  // `break`/`continue` are rejected when their loop depth equals the section's entry depth.
  int para_section_depth_ = 0;
  std::vector<int> para_loop_floors_;
  int unsafe_depth_ = 0;
  // Value-block/match-arm tails report a dedicated missing-value diagnostic; suppress the
  // generic void->T conversion error while the tail expression is built with an expected type.
  bool allow_void_value_tail_ = false;
  int catch_depth_ = 0;
  struct CatchScope {
    TypeId type;
    LocalId binding;
    LocalId value;
    LocalId tag;
    bool dynamic = false;
  };
  std::vector<CatchScope> catch_scopes_;
  std::uint32_t match_counter_ = 0;
  std::unordered_map<std::uint64_t, FuncId> method_ids_;
  std::unordered_map<std::uint64_t, FuncId> static_method_ids_;
  // Additional overloads for a static method name on a type.
  std::unordered_map<std::uint64_t, std::vector<FuncId>> static_method_overloads_;
  // Synthesized static interface defaults, keyed by method_key(concrete, name). Two
  // different defaults for the same concrete type/signature are an explicit ambiguity.
  std::unordered_map<std::uint64_t, std::pair<TypeId, const ast::InterfaceMethodDecl*>>
      synthesized_static_defaults_;
  // Provenance of each synthesized interface default (FuncId for instance methods, method
  // key for static defaults). Member lookup filters by evidence visibility and reports
  // cross-interface ambiguity for unrelated defaults with the same signature.
  struct SynthesizedDefaultSource {
    TypeId interface_type{};
    const ast::InterfaceMethodDecl* declaration = nullptr;
    // Evidence unit/visibility; 0xFFFFFFFFu marks an intrinsic conformance (class
    // declaration or generic instance) that is always visible.
    std::uint32_t unit = 0xFFFFFFFFu;
    ast::Visibility visibility = ast::Visibility::Public;
  };
  std::unordered_map<std::uint32_t, SynthesizedDefaultSource> default_method_sources_;
  std::unordered_map<std::uint64_t, SynthesizedDefaultSource> default_static_sources_;
  [[nodiscard]] bool default_method_visible(FuncId id) const;
  std::unordered_map<std::uint64_t, std::vector<FuncId>> static_operator_ids_;
  std::unordered_map<std::uint32_t, bool> static_operator_private_by_id_;
  std::unordered_map<std::uint32_t, TypeId> static_operator_owner_by_id_;
  std::unordered_map<std::uint64_t, std::vector<FuncId>> operator_ids_;
  std::unordered_set<std::uint32_t> operator_types_;
  std::unordered_map<std::uint64_t, std::uint32_t> operator_counts_;
  // Ordinal for each synthesized interface default method, so overloaded defaults get
  // distinct internal names.
  std::unordered_map<std::uint64_t, std::uint32_t> method_default_counts_;
  std::unordered_map<std::uint64_t, bool> method_private_;
  std::unordered_map<std::uint64_t, bool> static_method_private_;
  std::unordered_map<std::uint32_t, FuncId> ctor_ids_;
  std::unordered_map<std::uint32_t, std::vector<FuncId>> ctor_lists_;
  std::unordered_map<std::uint32_t, bool> ctor_private_by_id_;
  std::optional<FuncId> select_constructor(TypeId type,
                                           const std::vector<ast::Expr*>& args,
                                           const std::vector<InternedString>& names,
                                           bool any_named, Span span);
  // Pure recursive expression type query (see design_spec/overload-resolution.md). Returns
  // nullopt when the type cannot be uniquely determined; never emits diagnostics or HIR and
  // does not mutate persistent inference state.
  [[nodiscard]] std::optional<TypeId> infer_expr_type(const ast::Expr& expr,
                                                      TypeId expected = TypeId{});
  [[nodiscard]] std::optional<TypeId> infer_expr_impl(const ast::Expr& expr, TypeId expected,
                                                      InferQueryState& state);
  [[nodiscard]] std::optional<TypeId> infer_call_impl(const ast::CallExpr& call,
                                                      TypeId expected, InferQueryState& state);
  [[nodiscard]] std::optional<TypeId> infer_field_call_impl(const ast::CallExpr& call,
                                                            TypeId expected,
                                                            InferQueryState& state);
  [[nodiscard]] std::optional<TypeId> infer_interface_dispatch_return(
      TypeId interface_type, InternedString name, const ast::CallExpr& call,
      bool want_static, InferQueryState& state);
  [[nodiscard]] std::optional<TypeId> infer_common_type(TypeId a, TypeId b) const;
  // Infer a `para` section value with its block-prefix local declarations layered over the
  // enclosing inference overlay. Used to resolve the common element type before lifting.
  [[nodiscard]] std::optional<TypeId> infer_para_section_value_type(
      const ast::ParaSectionAst& section, TypeId expected);
  [[nodiscard]] TypeId infer_callee_result_type(FuncId function) const;
  // Return-type query for a non-generic overload set (no diagnostics; `any_viable` reports
  // whether at least one candidate bound the arguments).
  [[nodiscard]] std::optional<TypeId> infer_overload_return(
      const std::vector<FuncId>& candidates, std::size_t first_param,
      const ast::CallExpr& call, TypeId expected, InferQueryState& state, bool& any_viable);
  // Evaluates one generic declaration candidate for its return type. `rejected` is set when
  // the candidate definitively cannot bind the call; nullopt with rejected=false is
  // undecidable and callers must stay conservative.
  [[nodiscard]] std::optional<TypeId> infer_generic_decl_return(
      const ast::FuncDecl& declaration, std::uint32_t unit,
      const std::vector<std::pair<InternedString, TypeId>>& owner_bindings,
      const ast::CallExpr& call, TypeId expected, InferQueryState& state, bool& rejected);
  [[nodiscard]] TypeId lower_in_decl_unit(
      const ast::TypeExpr& type, std::uint32_t unit,
      const std::unordered_map<InternedString, TypeId>& bindings);
  std::unordered_map<std::uint32_t, bool> ctor_private_;
  std::unordered_map<std::uint32_t, FuncId> dtor_ids_;
  std::unordered_map<std::uint32_t, FuncId> copy_ctor_ids_;
  std::unordered_map<std::uint32_t, FuncId> move_ctor_ids_;
  std::unordered_map<std::uint32_t, FuncId> copy_assign_ids_;
  std::unordered_map<std::uint32_t, FuncId> move_assign_ids_;
  // Derived lifecycle operations (07 S07.4.R07, decision A): a no-hook struct whose member
  // tree declares hooks gets a synthesized copy/move/assign that calls them. These stay out
  // of the declared maps so the type remains a derived (not manual) lifecycle type.
  std::unordered_map<std::uint32_t, FuncId> derived_copy_ctor_ids_;
  std::unordered_map<std::uint32_t, FuncId> derived_move_ctor_ids_;
  std::unordered_map<std::uint32_t, FuncId> derived_copy_assign_ids_;
  std::unordered_map<std::uint32_t, FuncId> derived_move_assign_ids_;
  std::unordered_set<std::uint32_t> synthesizing_derived_hooks_;
  // HIR ids of `move x` expressions; a consuming read selects the move hooks.
  std::unordered_set<std::uint32_t> move_exprs_;
  [[nodiscard]] hir::ParamMode param_mode(ast::ParamMode mode) const;
  // A hook declared by the type itself; never synthesizes.
  [[nodiscard]] std::optional<FuncId> declared_hook_for(TypeId type, bool is_move,
                                                        bool assignment) const;
  [[nodiscard]] bool type_has_declared_hooks(TypeId type) const;
  // Whether a byte-level copy/move/assign of `type` would skip a member hook somewhere in
  // its tree (S07.4.R07). Scans fields, union members, variant payloads, and array elements.
  [[nodiscard]] bool member_hooks_needed(TypeId type, bool is_move, bool assignment) const;
  // Whether the derived operation can be synthesized: plain nested structs are supported;
  // hook-bearing union/variant/array members need their own derived operations first.
  [[nodiscard]] bool derived_hook_supported(TypeId type, bool is_move,
                                            bool assignment) const;
  // Defensive guard for erroneous unions: decision 91 rejects hook-bearing and managed
  // members at declaration, so a well-formed union returns false here.
  [[nodiscard]] bool union_has_lifecycle_members(TypeId type) const;
  [[nodiscard]] FuncId synthesize_derived_hook(TypeId type, bool is_move, bool assignment);
  [[nodiscard]] std::optional<FuncId> hook_for(TypeId type, bool is_move, bool assignment);
  [[nodiscard]] std::vector<FuncId> matching_operators(TypeId owner, InternedString symbol,
                                                       TypeId operand,
                                                       bool has_operand) const;
  [[nodiscard]] std::vector<FuncId> matching_static_operators(TypeId owner,
                                                              InternedString symbol,
                                                              TypeId left,
                                                              TypeId right) const;
  [[nodiscard]] std::vector<FuncId> matching_operators_multi(
      TypeId owner, InternedString symbol,
      const std::vector<TypeId>& operands) const;
  // Parameter types of concrete owner's `operator[]` overloads with `count` operands when
  // all candidates share one parameter type tuple (const/non-const variants included).
  // Returns nullopt for no candidates or multiple distinct parameter tuples.
  [[nodiscard]] std::optional<std::vector<TypeId>> user_index_operand_types(
      TypeId owner, std::size_t count) const;
  [[nodiscard]] std::optional<FuncId> select_operator(TypeId owner, std::string_view symbol,
                                                      TypeId operand, bool has_operand,
                                                      Span span);
  [[nodiscard]] HirExprId build_operator_call(FuncId callee,
                                              const std::optional<hir::HirPlace>& receiver_place,
                                              HirExprId receiver_value, HirExprId operand,
                                              bool has_operand, Span span);
  [[nodiscard]] HirExprId build_operator_call_multi(
      FuncId callee, const std::optional<hir::HirPlace>& receiver_place,
      HirExprId receiver_value, const std::vector<HirExprId>& operands, Span span);
  [[nodiscard]] std::optional<HirExprId> build_user_binary(
      const std::optional<hir::HirPlace>& lhs_place, HirExprId lhs_value,
      const std::optional<hir::HirPlace>& rhs_place, HirExprId rhs_value, BinaryOp op,
      Span span);
  [[nodiscard]] std::optional<HirExprId> build_static_binary(
      const std::optional<hir::HirPlace>& lhs_place, HirExprId lhs_value,
      const std::optional<hir::HirPlace>& rhs_place, HirExprId rhs_value, BinaryOp op,
      Span span);
  void lower_static_operator(
      const ast::FuncDecl* method, TypeId owner, std::uint32_t unit,
      const std::vector<std::pair<InternedString, TypeId>>& bindings);
  [[nodiscard]] std::optional<HirExprId> build_user_unary(
      const std::optional<hir::HirPlace>& operand_place, HirExprId operand_value,
      UnaryOp op, Span span);
  [[nodiscard]] hir::HirPlace materialize_operator_receiver(
      const std::optional<hir::HirPlace>& place, HirExprId value, Span span);
  struct InterfaceSig {
    InternedString name;
    TypeId return_type;
    std::vector<TypeId> params;
    std::vector<InternedString> param_names;
    std::vector<hir::ParamMode> param_modes;
    bool is_const = false;
    bool is_static = false;
    bool is_virtual = false;
    bool is_final = false;
    bool is_unsafe = false;
    bool is_noexcept = false;
    bool returns_ref = false;
    bool returns_const_ref = false;
    bool is_operator = false;
    InternedString operator_symbol;
    std::vector<InternedString> type_params;
    std::vector<ast::ConstraintExpr*> type_constraints;
    std::vector<bool> value_params;
    const ast::InterfaceMethodDecl* declaration = nullptr;
  };
  std::unordered_map<std::string, std::pair<const ast::InterfaceDecl*, std::uint32_t>>
      interface_decls_;
  std::unordered_map<std::string, std::vector<GenericInterfaceDecl>> generic_interfaces_;
  struct GenericTypeOverride {
    enum class Kind { Class, Variant, Union, Interface };
    Kind kind = Kind::Class;
    std::string name;
    std::uint32_t unit = 0;
    std::uint32_t ordinal = 0;
    const void* declaration = nullptr;
  };
  std::optional<GenericTypeOverride> current_generic_type_override_;
  std::unordered_map<std::uint32_t, GenericTypeOverride> generic_type_origins_;
  std::unordered_map<std::string, TypeId> interface_instances_;
  std::unordered_map<std::uint32_t, std::pair<const ast::InterfaceDecl*, std::uint32_t>>
      interface_instance_decls_;
  // Type-parameter bindings of generic interface instances, for lowering default method bodies.
  std::unordered_map<std::uint32_t,
                     std::vector<std::pair<InternedString, TypeId>>>
      interface_instance_bindings_;
  // Value-parameter bindings of generic interface instances (`<N: isize>`).
  std::unordered_map<std::uint32_t,
                     std::vector<std::pair<InternedString, std::int64_t>>>
      interface_instance_value_bindings_;
  std::unordered_set<std::string> interface_instances_in_progress_;
  TypeId instantiate_interface(const ast::InterfaceDecl* declaration,
                               std::uint32_t unit, const std::vector<TypeId>& arguments,
                               const std::vector<std::int64_t>& value_arguments,
                               Span span, std::uint32_t ordinal = 0);
  std::unordered_map<std::uint32_t, std::vector<InterfaceSig>> interface_sigs_;
  // Guards the recursive interface-signature collection against cyclic inheritance.
  std::unordered_set<std::uint32_t> interface_sigs_in_progress_;
  std::unordered_map<std::uint32_t, std::vector<InterfaceSig>> dispatchable_sigs_;
  std::unordered_map<std::uint32_t, std::vector<TypeId>> interface_supers_;
  std::vector<std::pair<TypeId, const ast::InterfaceDecl*>> all_interfaces_;
  std::unordered_map<std::uint32_t, std::vector<TypeId>> class_interfaces_;
  std::vector<ExtensionEvidence> extension_evidence_;
  // Declaration unit of each non-builtin type (generic instances map to their template's
  // unit). Builtin/prelude types absent from this map belong to "std".
  std::unordered_map<std::uint32_t, std::uint32_t> type_decl_units_;
  // Set while lowering a generic declaration's constraint whose visibility must be judged
  // at the call site rather than in the template's declaration unit.
  std::optional<std::uint32_t> conformance_consumer_override_;
  struct AliasSymbol {
    const ast::TypeAliasDecl* declaration = nullptr;
    std::uint32_t unit = 0;
    ast::Visibility visibility = ast::Visibility::None;
  };
  std::unordered_map<std::string, std::vector<AliasSymbol>> aliases_;
  void declare_aliases();
  void diagnose_recursive_aliases();
  // An alias and a type name cannot denote the same name in the same unit.
  void check_type_name_conflicts();
  [[nodiscard]] std::optional<AliasSymbol> find_alias(std::string_view name, Span span);
  // Transparent expansion (S10.3.R06): binds the alias parameters and lowers its target.
  [[nodiscard]] TypeId expand_alias(const AliasSymbol& alias,
                                    const std::vector<TypeId>& arguments,
                                    const std::vector<std::int64_t>& value_arguments,
                                    Span span);
  int alias_depth_ = 0;
  // Aliases currently being expanded; a repeat is a recursive alias (S10.3.R06.6).
  std::unordered_set<const ast::TypeAliasDecl*> alias_visiting_;
  // Aliases already diagnosed as directly or indirectly recursive at declaration time.
  std::unordered_set<const ast::TypeAliasDecl*> recursive_aliases_;
  // `extend T { methods }`; keyed by the resolved owner type. Methods of generic builtins
  // (`Option<T>` / `Result<T, E>`, or a user generic struct/class) are stored per instance
  // and registered when the instance is created.
  struct ExtensionMethod {
    const ast::FuncDecl* declaration = nullptr;
    std::uint32_t unit = 0;
    ast::Visibility visibility = ast::Visibility::None;
  };
  std::unordered_map<std::uint32_t, std::vector<ExtensionMethod>> extension_methods_;
  struct BuiltinExtension {
    const ast::FuncDecl* declaration = nullptr;
    std::uint32_t unit = 0;
    std::vector<InternedString> type_params;  // parallel to the instantiation arguments
    std::vector<InternedString> value_params;  // declaration value parameters
    Span span;
    // Set for a unit-qualified target (`extend a.b.G<T>`): the named unit must own G.
    bool has_target_unit = false;
    std::uint32_t target_unit = 0;
    ast::Visibility visibility = ast::Visibility::None;
  };
  std::unordered_map<std::string, std::vector<BuiltinExtension>> builtin_extensions_;
  std::unordered_set<std::uint32_t> builtin_extensions_ready_;
  // `extend I { ... }` / `extend I<T> { ... }`: default-like methods attached to an
  // interface and materialized lazily per concrete receiver type and method name. They
  // are not part of the interface contract or itable (static-only, never on `dynamic I`).
  struct InterfaceExtensionMethod {
    const ast::FuncDecl* declaration = nullptr;
    std::uint32_t unit = 0;
    ast::Visibility visibility = ast::Visibility::None;
    // Target type parameter names written in `extend I<T, ...>` (empty for non-generic I).
    std::vector<InternedString> target_type_params;
  };
  std::unordered_map<const ast::InterfaceDecl*, std::vector<InterfaceExtensionMethod>>
      interface_extensions_;
  std::unordered_map<std::uint32_t,
                     std::pair<const ast::InterfaceDecl*, std::uint32_t>>
      interface_decl_by_type_;
  std::unordered_map<const ast::FuncDecl*, std::unordered_set<std::uint32_t>>
      materialized_interface_extensions_;
  std::unordered_set<std::string> interface_extension_materializing_;
  std::uint32_t interface_extension_instance_counter_ = 0;
  void collect_interface_extensions_for_type(const ast::ExtendDecl* declaration,
                                             TypeId interface_type, std::uint32_t unit);
  void collect_interface_extensions_for_template(
      const std::vector<BuiltinExtension>& extensions,
      const ast::InterfaceDecl* interface_decl, std::uint32_t interface_unit);
  [[nodiscard]] bool same_interface_extension_signature(
      const ast::FuncDecl& left, const ast::FuncDecl& right);
  void ensure_interface_extensions(TypeId owner, InternedString name);
  void materialize_interface_extension(TypeId owner, const InterfaceExtensionMethod& ext,
                                       const std::vector<TypeId>& interface_arguments);
  // Effective visibility of extension declarations: keyed by the AST method declaration
  // and by the lowered function id for the dispatch-time visibility check.
  std::unordered_map<const ast::FuncDecl*, ast::Visibility> extension_decl_visibility_;
  std::unordered_map<std::uint32_t, ast::Visibility> extension_func_visibility_;
  [[nodiscard]] ast::Visibility extension_decl_visibility_of(
      const ast::FuncDecl* declaration) const;
  [[nodiscard]] bool extension_func_visible(FuncId id, std::uint32_t unit) const;
  void record_extension_visibility(const ast::FuncDecl* declaration,
                                   ast::Visibility visibility);
  void record_extension_function(FuncId id, const ast::FuncDecl* declaration);
  // Declaring unit of each extension method; extension methods are visible only when that
  // unit is directly used (S15.3.R02) and never satisfy members/conformance. A key holds one
  // primary method here; same-named extensions from other units live in the extra tables.
  std::unordered_map<std::uint64_t, std::uint32_t> extension_method_units_;
  struct ExtensionMethodInstance {
    FuncId id;
    std::uint32_t unit = 0;
  };
  std::unordered_map<std::uint64_t, std::vector<ExtensionMethodInstance>>
      extra_extension_methods_;
  [[nodiscard]] bool is_extension_method(std::uint64_t key) const {
    return extension_method_units_.contains(key);
  }
  [[nodiscard]] bool method_visible(std::uint64_t key) const;
  struct MethodConstraintCheck {
    std::uint32_t unit = 0;
    std::vector<std::pair<InternedString, TypeId>> bindings;
    std::vector<std::pair<InternedString, ast::ConstraintExpr*>> constraints;
  };
  std::unordered_map<std::uint32_t, MethodConstraintCheck> method_constraints_;
  void register_method_constraints(
      FuncId id,
      const std::vector<std::pair<InternedString, ast::ConstraintExpr*>>& outer_constraints,
      std::uint32_t unit,
      const std::vector<std::pair<InternedString, TypeId>>& bindings);
  [[nodiscard]] bool method_constraints_hold(FuncId id, std::string* unmet = nullptr);
  [[nodiscard]] bool outer_constraints_hold(
      const ast::FuncDecl& declaration, std::uint32_t unit,
      const std::vector<std::pair<InternedString, TypeId>>& bindings,
      std::string* unmet = nullptr);
  struct MethodResolution {
    FuncId id;
    bool found = false;
    bool ambiguous = false;
    bool has_invisible = false;
    bool invisible_private = false;
    std::uint32_t invisible_unit = 0;
    bool const_violation = false;
    bool constraint_violation = false;
    std::string constraint_message;
    // More than one viable member overload: the call site resolves them from the
    // argument list (extension-method ambiguity stays in `ambiguous`).
    std::vector<FuncId> overloads;
  };
  [[nodiscard]] MethodResolution resolve_method(TypeId owner, InternedString name);
  [[nodiscard]] std::optional<FuncId> find_method(TypeId owner,
                                                  InternedString name);
  [[nodiscard]] std::optional<FuncId> find_static_method(TypeId owner,
                                                         InternedString name);
  [[nodiscard]] std::optional<TypeId> static_call_owner(const ast::Expr& base);
  // The variant type named by `V` or `V<T>` in `V.Alt` / `V.Alt(...)`.
  // Variant type named by a `V` / `Gen<...>` base. For a TypeName base, `lowered_base`
  // receives the lowered type (the error type when lowering failed) so callers can stop
  // without lowering the same type expression again and cascading diagnostics.
  [[nodiscard]] std::optional<TypeId> variant_type_of_base(const ast::Expr& base,
                                                           TypeId* lowered_base = nullptr);
  void record_builtin_extensions();
  void declare_builtin_extension_methods(std::string_view base_name,
                                         const std::vector<TypeId>& arguments,
                                         TypeId instance);
  std::unordered_set<std::string> reported_missing_generic_types_;
  // Interface extension methods rejected during materialization (for example a move
  // receiver on a class receiver); call sites suppress a cascaded "no method" error.
  std::unordered_set<std::uint64_t> rejected_interface_extension_methods_;
  std::unordered_map<std::string, std::vector<GenericDecl>> generic_decls_;
  std::unordered_map<std::string, std::vector<GenericVariantDecl>> generic_variant_decls_;
  std::unordered_map<std::string, std::vector<GenericUnionDecl>> generic_union_decls_;
  bool same_constraint_list(const std::vector<ast::ConstraintExpr*>& left,
                            const std::vector<ast::ConstraintExpr*>& right) const;
  bool same_value_param_shape(const std::vector<bool>& left,
                              const std::vector<bool>& right) const;
  bool same_outer_constraint_list(
      const std::vector<std::pair<InternedString, ast::ConstraintExpr*>>& left,
      const std::vector<std::pair<InternedString, ast::ConstraintExpr*>>& right) const;
  bool func_has_where(const ast::FuncDecl& declaration) const;
  std::string outer_where_key(
      const std::vector<std::pair<InternedString, ast::ConstraintExpr*>>& constraints) const;
  std::unordered_map<std::uint32_t, std::string> method_outer_keys_;
  bool generic_constraints_satisfied(
      const std::vector<InternedString>& params,
      const std::vector<ast::ConstraintExpr*>& constraints,
      const std::vector<bool>& value_flags,
      const std::vector<TypeId>& type_args,
      const std::vector<std::int64_t>& value_args, std::uint32_t unit);
  // Generic declarations are stored across all loaded units. A declaration in the current
  // unit shadows same-name declarations from imported/prelude units (15 S15.5.R02.3), so
  // callers resolve generic names through these filtered accessors.
  [[nodiscard]] bool has_local_named_type(std::string_view name) const;
  [[nodiscard]] std::vector<GenericDecl> preferred_generic_classes(
      std::string_view name) const;
  [[nodiscard]] std::vector<GenericVariantDecl> preferred_generic_variants(
      std::string_view name) const;
  [[nodiscard]] std::vector<GenericUnionDecl> preferred_generic_unions(
      std::string_view name) const;
  [[nodiscard]] std::vector<GenericInterfaceDecl> preferred_generic_interfaces(
      std::string_view name) const;
  const GenericDecl& select_generic_class(const std::vector<GenericDecl>& candidates,
                                          const std::vector<TypeId>& type_args,
                                          const std::vector<std::int64_t>& value_args,
                                          Span span);
  const GenericVariantDecl& select_generic_variant(
      const std::vector<GenericVariantDecl>& candidates,
      const std::vector<TypeId>& type_args, Span span);
  const GenericUnionDecl& select_generic_union(
      const std::vector<GenericUnionDecl>& candidates,
      const std::vector<TypeId>& type_args,
      const std::vector<std::int64_t>& value_args, Span span);
  const GenericInterfaceDecl& select_generic_interface(
      const std::vector<GenericInterfaceDecl>& candidates,
      const std::vector<TypeId>& type_args,
      const std::vector<std::int64_t>& value_args, Span span);
  struct GenericInstanceArgs {
    std::string name;
    std::vector<TypeId> type_arguments;
    std::vector<std::int64_t> value_arguments;
  };
  // Type arguments of each instantiated generic type, for inference from a target type.
  std::unordered_map<std::uint32_t, GenericInstanceArgs> generic_instance_args_;
  // Declaration of each instantiated generic type, for default member initializers.
  std::unordered_map<std::uint32_t, const ast::StructDecl*> generic_instance_decls_;
  // Type/value parameter bindings of generic instances, used when evaluating default member
  // initializers outside the instantiation pass.
  std::unordered_map<std::uint32_t, std::vector<std::pair<InternedString, TypeId>>>
      generic_instance_type_bindings_;
  std::unordered_map<std::uint32_t, std::vector<std::pair<InternedString, std::int64_t>>>
      generic_instance_value_bindings_;
  struct GenericFuncDecl {
    const ast::FuncDecl* declaration = nullptr;
    std::uint32_t unit = 0;
    ast::Visibility visibility = ast::Visibility::Internal;
    // Position among same-name generic declarations in the unit; keeps instantiated
    // symbols distinct when overloads bind the same type arguments.
    std::uint32_t ordinal = 0;
  };
  // Same-name generic functions in different units coexist; resolution prefers the current
  // unit and otherwise the first visible declaration (mirrors `function_symbols_`).
  std::unordered_map<std::string, std::vector<GenericFuncDecl>> generic_funcs_;
  [[nodiscard]] std::vector<const GenericFuncDecl*> find_generic_functions(
      const std::string& name) const;
  enum class ConstraintOutcome { Satisfied, Unsatisfied, UnknownPredicate };
  [[nodiscard]] ConstraintOutcome evaluate_constraint(
      TypeId argument, const ast::ConstraintExpr& constraint,
      InternedString* unknown_predicate = nullptr);
  // Binds unbound sibling type parameters from nominal conformance evidence of an
  // already-bound parameter (for example `T: IIter<U>` + `T = It`, `It : IIter<int>`).
  void infer_constraint_bindings(
      const ast::FuncDecl& declaration,
      std::unordered_map<InternedString, TypeId>& bindings) const;
  // Shared generic-candidate matching: per-argument expected-type inference, structural
  // binding, conversion/mode quality and where-constraint filtering. Unlike the legacy
  // structural filter, a bound type parameter accepts an implicitly convertible argument
  // and the returned bindings seed the lowering inference so it need not re-derive them.
  struct GenericCandidateMatch {
    bool rejected = false;
    // Set when the rejection is due to a non-storable type argument (10 S10.3.R01) so
    // overload selection can report that instead of a generic "no matching overload".
    TypeId non_storable_argument{};
    InternedString non_storable_param;
    std::unordered_map<InternedString, TypeId> bindings;
    std::vector<std::pair<int, int>> quality;
  };
  // Shared structural type-pattern matcher used by generic candidate matching (Strict),
  // expected-type backfill (Expected) and generic construction inference (Loose).
  struct TypePatternScope {
    const ast::FuncDecl* function = nullptr;
    const ast::StructDecl* structure = nullptr;
    const std::vector<std::pair<InternedString, TypeId>>* owner_bindings = nullptr;
  };
  enum class TypePatternMode : std::uint8_t { Strict, Expected, Loose };
  struct TypePatternResult {
    bool matched = true;
    bool conflict = false;     // Loose: a type parameter was bound to two different types
    bool undecidable = false;  // Strict: a concrete pattern could not be lowered
  };
  [[nodiscard]] std::optional<InternedString> pattern_type_param(
      const TypePatternScope& scope, const ast::TypeExpr* type) const;
  [[nodiscard]] TypePatternResult match_type_pattern(
      const ast::TypeExpr* pattern, TypeId actual, std::uint32_t unit,
      const TypePatternScope& scope,
      std::unordered_map<InternedString, TypeId>& bindings, TypePatternMode mode);
  [[nodiscard]] GenericCandidateMatch match_generic_candidate(
      const ast::FuncDecl& declaration, std::uint32_t unit,
      const std::vector<std::pair<InternedString, TypeId>>& owner_bindings,
      const ast::CallExpr& call, const std::vector<CallArgumentInfo>& arguments,
      const std::vector<TypeId>* explicit_types, TypeId expected = TypeId{},
      InferQueryState* state = nullptr);
  // Lenient expected-type pattern match: fills unbound type parameters from the expected
  // result shape. Existing bindings win, and a shape mismatch rejects the trial bindings.
  [[nodiscard]] bool bind_expected_type_pattern(
      const ast::TypeExpr* pattern, TypeId actual, std::uint32_t unit,
      const ast::FuncDecl& declaration,
      const std::vector<std::pair<InternedString, TypeId>>& owner_bindings,
      std::unordered_map<InternedString, TypeId>& bindings);
  // Per-candidate argument typing for concrete overloads: arguments are re-inferred with
  // the candidate's parameter type as expected before conversion/mode ranking.
  [[nodiscard]] std::optional<std::vector<std::pair<int, int>>>
  match_arguments_with_expected(const std::vector<CallArgumentInfo>& arguments,
                                const std::vector<ast::Expr*>& args,
                                const std::vector<OverloadParameter>& parameters,
                                InferQueryState* state = nullptr);
  [[nodiscard]] std::optional<std::vector<std::pair<int, int>>>
  match_concrete_candidate(FuncId function, std::size_t first_param,
                           const std::vector<ast::Expr*>& args,
                           const std::vector<CallArgumentInfo>& arguments,
                           InferQueryState* state = nullptr);
  // Selects the unique viable generic candidate; reports no-match/ambiguity and returns
  // nullptr (callers distinguish "no candidates" from "reported" via the input size).
  // `inferred_bindings` receives the selected candidate's inferred type arguments.
  [[nodiscard]] const GenericFuncDecl* choose_generic_function(
      const std::vector<const GenericFuncDecl*>& candidates, const ast::CallExpr& call,
      Span span, std::string_view what,
      std::unordered_map<InternedString, TypeId>* inferred_bindings = nullptr,
      TypeId expected = TypeId{});
  std::unordered_map<std::string, FuncId> generic_func_instances_;
  struct GenericMethodDecl {
    const ast::FuncDecl* declaration = nullptr;
    std::uint32_t unit = 0;
    TypeId owner;
    bool is_extension = false;
    // Target-type bindings for generic builtin extensions (`extend Option<T>` → T=int).
    std::vector<std::pair<InternedString, TypeId>> owner_bindings;
    // Position among same-name generic methods of the owner; keeps instantiated symbols
    // distinct when overloads bind the same type arguments.
    std::uint32_t ordinal = 0;
    // Target-type value bindings for generic interface instances (`<N: isize>`).
    std::vector<std::pair<InternedString, std::int64_t>> owner_value_bindings;
  };
  std::unordered_map<std::uint64_t, GenericMethodDecl> generic_methods_;
  // Additional same-name generic method declarations of the owner (overloads).
  std::unordered_map<std::uint64_t, std::vector<GenericMethodDecl>> extra_generic_methods_;
  std::unordered_map<std::uint64_t, std::vector<GenericMethodDecl>>
      extra_generic_extension_methods_;
  struct GenericMethodResolution {
    std::vector<GenericMethodDecl> candidates;
    bool has_invisible = false;
    std::uint32_t invisible_unit = 0;
  };
  [[nodiscard]] GenericMethodResolution resolve_generic_method_decl(
      TypeId owner, InternedString name);
  struct GenericMethodChoice {
    const GenericMethodDecl* declaration = nullptr;
    bool reported = false;
    std::unordered_map<InternedString, TypeId> bindings;
  };
  [[nodiscard]] GenericMethodChoice choose_generic_method(
      const std::vector<GenericMethodDecl>& candidates, const ast::CallExpr& call,
      Span span, std::string_view what, bool is_static,
      TypeId expected = TypeId{});
  std::unordered_map<std::string, FuncId> generic_method_instances_;
  std::deque<ast::FuncDecl> synthetic_func_decls_;
  std::unordered_map<const ast::InterfaceMethodDecl*, const ast::FuncDecl*>
      synthetic_interface_funcs_;
  std::unordered_map<std::string, TypeId> generic_instances_;
  std::unordered_set<std::string> generic_in_progress_;
  std::unordered_map<InternedString, TypeId> type_bindings_;
  InferenceOrigin inference_evidence_origin_ = InferenceOrigin::Expected;
  bool inference_resolve_tentative_ = false;
  std::unique_ptr<InferenceContext> inference_;
  // Temporary type overlay for locals declared in value-block prefixes while inferring the
  // block's tail expression (saved/restored around each branch; never reaches HIR).
  std::unordered_map<InternedString, TypeId> infer_local_types_;
  std::size_t infer_expr_mark_ = 0;
  std::size_t infer_stmt_mark_ = 0;
  std::size_t infer_func_mark_ = 0;
  std::size_t infer_body_mark_ = 0;
  FuncId infer_owner_func_;
  std::size_t infer_owner_local_mark_ = 0;
  struct DefaultArgument {
    std::uint32_t unit = 0;
    const ast::Expr* expr = nullptr;
    ManifestConstant constant;
    bool has_constant = false;
    bool invalid = false;
  };
  std::unordered_map<std::uint32_t, std::vector<DefaultArgument>> parameter_defaults_;
  std::unordered_set<std::uint64_t> reported_default_argument_errors_;
  bool allow_self_in_types_ = false;
  std::unordered_map<InternedString, std::vector<ExternVarSymbol>> extern_vars_;
  [[nodiscard]] std::optional<ExternVarRef> find_extern_var(InternedString name, Span span,
                                                            bool report_ambiguous = true);
  [[nodiscard]] std::optional<ExternVarRef> find_extern_var_in_unit(std::uint32_t unit,
                                                                   InternedString name) const;
  [[nodiscard]] InternedString unit_global_symbol(std::uint32_t unit,
                                                  InternedString name);
  // A unit is reachable by name only through a direct `use` edge (or from itself).
  [[nodiscard]] bool unit_imported(std::uint32_t unit) const;
  std::vector<BodyEntry> bodies_;
  // Library units whose bodies are built on demand; the implicit core prelude units.
  std::vector<std::uint32_t> lazy_bodies_units_;
  // Bodies of methods synthesized from generic extensions (`extend Option<T>`); they are
  // checked only when the method is actually resolved by a call.
  std::unordered_map<std::uint32_t, BodyEntry> lazy_extension_bodies_;
  // Whether the current method body has a move receiver (`this` points at an owned value).
  bool current_receiver_by_value_ = false;
  // True while lowering an instantiated generic body: builtin intrinsic interface methods
  // (currently IFormattable.to_string) are materialized only in that constrained context.
  bool building_generic_body_ = false;
  // Set while a generic instance body is built; error() copies these notes (innermost first).
  std::vector<std::string> current_instance_notes_;
  // Nesting depth of generic type instantiations currently being expanded (S10.5.R03.4).
  std::size_t generic_depth_ = 0;
  std::vector<std::pair<TypeId, const ast::StructDecl*>> declared_structs_;
  std::vector<PendingAggregate> pending_aggregates_;
  std::vector<PendingUnion> pending_unions_;
  std::vector<PendingVariant> pending_variants_;

  [[nodiscard]] static std::uint64_t method_key(TypeId owner, InternedString name) {
    return (static_cast<std::uint64_t>(owner.value()) << 32) | name.value();
  }
};

}  // namespace muc
