// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the LLVM generator implementation class (declarations)
// not:       the codegen_llvm entry point (llvm_codegen.cpp) or method bodies
// pass:      codegen
// concept:   LLVM code generation internals

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include <llvm/IR/DIBuilder.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/InstrTypes.h>
#include <llvm/IR/Module.h>
#include <llvm/Target/TargetMachine.h>

#include "base/string_interner.hpp"
#include "codegen/debug_info.hpp"
#include "codegen/llvm_codegen.hpp"
#include "config/target_info.hpp"
#include "mir/mir.hpp"
#include "source/source_manager.hpp"
#include "types/type_table.hpp"

namespace muc {
namespace codegen_detail {

class Generator {
 public:
  Generator(const mir::MirUnit& unit, const TypeTable& types, const TargetInfo& target,
            const StringInterner& interner, const SourceManager& sources, OptLevel opt,
            bool debug_info, bool mingw_windows, bool single_thread,
            bool debug_allocator = false);
  ~Generator();
  llvm::DIFile* debug_file(Span span);
  void create_debug_info();
  void attach_debug_subprogram(const mir::MirFunction& function,
                               llvm::Function* llvm_function);
  void set_debug_location(llvm::IRBuilder<>& builder, Span span);
  bool build();
  [[nodiscard]] std::string ir() const;
  bool write_object(const std::filesystem::path& path);
  [[nodiscard]] const std::string& error() const;
  [[nodiscard]] const std::string& llvm_layout() const;
  // True when the module references muc_rt_gate_* and must link the sync runtime.
  [[nodiscard]] bool uses_gate_runtime() const { return uses_gate_runtime_; }
  // True when the module references muc_task_* and must link the task runtime.
  [[nodiscard]] bool uses_task_runtime() const { return uses_task_runtime_; }
  bool verify_module();
  void optimize_module();
  static void initialize_targets();
  bool fail(std::string message);
  [[nodiscard]] llvm::Type* type(TypeId id);
  // ConstantInt from a 64-bit bit pattern, masked to the target integer width so a
  // sign-extended negative value never violates APInt's width invariant.
  [[nodiscard]] llvm::ConstantInt* int_constant(llvm::Type* storage, std::uint64_t value);
  // Builds a constant aggregate/scalar from little-endian raw bytes (GlobalInitializer::Bytes).
  [[nodiscard]] llvm::Constant* constant_from_bytes(llvm::Type* storage, TypeId type_id,
                                                    const std::vector<std::uint8_t>& bytes,
                                                    std::size_t& offset);
  [[nodiscard]] bool is_float(TypeId id) const;
  [[nodiscard]] bool is_signed(TypeId id) const;
  void build_function_declaration(const mir::MirFunction& function);
  void build_function_body(const mir::MirFunction& function);
  // Generates the C `main` entry wrapper that runs unit initialization, registers each
  // completed unit's cleanup with `atexit`, and calls the user entry point.
  bool build_entry_wrapper();
  // Runtime guard: task/para creation on the unit initialization path aborts (S15.7.R01.4).
  void check_unit_init_task_guard(llvm::IRBuilder<>& builder);
  llvm::Value* slot(MirLocalId id);
  llvm::Value* place_address(llvm::IRBuilder<>& builder, const mir::Place& place);
  // Type of a place after its first `projection_count` projections.
  [[nodiscard]] TypeId place_type_at(const mir::Place& place,
                                     std::size_t projection_count) const;
  // When the place ends in a VariantTag projection on a niche Option, returns true with
  // the variant type and the payload-only place used to derive the dynamic tag.
  [[nodiscard]] bool niche_variant_tag_place(const mir::Place& place,
                                             TypeId& variant_type,
                                             mir::Place& payload_place) const;
  // Computes the niche variant tag from its payload storage (null = None(0), value = Some(1)).
  llvm::Value* emit_niche_tag(llvm::IRBuilder<>& builder, TypeId variant_type,
                              llvm::Value* payload_address);
  llvm::Value* iface_vtable(const mir::MirUnit::Conformance& conformance);
  // Returns the itable for a runtime class tag; null when the class does not conform.
  llvm::Function* iface_table(TypeId interface_type);
  // Type metadata descriptor for a type id, and the id -> descriptor lookup used by
  // `type_info` queries. The descriptor/table are emitted only for referenced types.
  llvm::StructType* typeinfo_struct_type();
  llvm::GlobalVariable* typeinfo_descriptor(TypeId type);
  llvm::Function* typeinfo_lookup();
  // Per-class drop: decrement the refcount; at zero run the user destructor, drop class-typed
  // fields, then free the object.
  llvm::Function* class_drop(TypeId id);
  // Whether a whole aggregate value (variant / struct / static array) owns managed handles
  // and therefore needs a per-type tag-aware lifecycle helper. Handle-typed and POD values
  // are answered by needs_lifecycle directly and never reach the helpers. The type table
  // cannot see user destructors, so a nested leaf dtor also forces the helper.
  [[nodiscard]] bool value_has_dtor(TypeId id) const;
  [[nodiscard]] bool aggregate_lifecycle(TypeId id) const;
  llvm::Value* operand_address(llvm::IRBuilder<>& builder, const mir::Operand& value);
  static llvm::Value* data_pointer_of(llvm::IRBuilder<>& builder, llvm::Value* value);
  // Byte offset of element data inside an RC dynamic-array block: at least the 16-byte
  // `{rc, len}` header, rounded up to the element type's natural alignment so
  // over-aligned elements stay aligned (13 S13.3.R02.3).
  [[nodiscard]] std::uint64_t array_data_offset(TypeId element) const;
  // Address of the active-borrow word: class objects only (non-managed classes carry it
  // in the object header); fixed-storage arrays have no borrow word.
  llvm::Value* borrow_word_address(llvm::IRBuilder<>& builder, TypeId type_id,
                                   llvm::Value* handle);
  // Release the managed subtree stored at `addr` (pointer to a slot of `type_id`).
  void emit_release_at(llvm::IRBuilder<>& builder, TypeId type_id, llvm::Value* addr);
  // Retain the managed subtree stored at `addr`. A struct with a user destructor is left
  // bitwise: its copy hooks (S07 manual lifecycle) own the deep copy, so the compiler must
  // not invent a second one; its release side still runs the user destructor.
  void emit_retain_at(llvm::IRBuilder<>& builder, TypeId type_id, llvm::Value* addr);
  // Retain a class object through a handle whose concrete class is known at compile time;
  // shared classes use the atomic count.
  void emit_retain_handle(llvm::IRBuilder<>& builder, TypeId concrete, llvm::Value* object);
  // Retain a class object reached through a dynamic interface value; the itable flag selects
  // the atomic shared path. `object` must be non-null, and `itable` is its table.
  void emit_retain_dynamic(llvm::IRBuilder<>& builder, llvm::Value* object,
                           llvm::Value* itable);
  llvm::Function* aggregate_release_fn(TypeId id);
  llvm::Function* aggregate_retain_fn(TypeId id);
  llvm::Function* build_aggregate_fn(TypeId id, bool retain,
                                     std::unordered_map<std::uint32_t, llvm::Function*>& cache);
  llvm::Value* struct_field_address(llvm::IRBuilder<>& builder, TypeId id,
                                    llvm::Value* base, std::uint32_t index,
                                    [[maybe_unused]] bool object);
  llvm::Value* object_address(llvm::IRBuilder<>& builder, TypeId id, llvm::Value* base,
                              std::uint32_t index);
  llvm::Type* object_type(TypeId id);
  llvm::GlobalVariable* extern_global(InternedString name, TypeId type_id);
  llvm::Value* string_literal(std::string_view text);
  [[nodiscard]] std::pair<std::string, int> source_location(Span span) const;
  // Toolchain runtime hooks: they report the failure and terminate. Replacing terminate with
// Mulan exception handling relies on the exception model.
  void create_runtime();
  // All heap storage goes through the runtime allocator: it owns the header and zeroes the
  // payload, so `free` needs no size (runtime-abi.md §4). `align` must be a power of two.
  llvm::Value* emit_alloc(llvm::IRBuilder<>& builder, llvm::Value* bytes,
                          std::uint64_t align);
  void emit_free(llvm::IRBuilder<>& builder, llvm::Value* pointer);
  void branch_on_failure(llvm::IRBuilder<>& builder, llvm::Value* condition,
                         BlockId fail_block);
  // Joins must not continue with a runtime error status; generated code aborts.
  void emit_task_join_status_check(llvm::IRBuilder<>& builder, llvm::Value* status);
  void emit_guard(llvm::IRBuilder<>& builder, llvm::Value* condition, llvm::Function* hook,
                  const std::vector<llvm::Value*>& args);
  llvm::Function* env_drop(TypeId env_type);
  llvm::Function* delegate_thunk(FuncId id);
  llvm::Value* operand(llvm::IRBuilder<>& builder, const mir::Operand& value);
  llvm::Value* rvalue(llvm::IRBuilder<>& builder, const mir::Rvalue& value);
  // Byte size of an aggregate value that is copied/zeroed as a byte block; 0 otherwise.
  [[nodiscard]] std::uint64_t large_aggregate_bytes(TypeId type) const;
  llvm::Value* lower_unary(llvm::IRBuilder<>& builder, UnaryOp op, llvm::Value* value,
                           TypeId type_id);
  llvm::Value* compare(llvm::IRBuilder<>& builder, BinaryOp op, llvm::Value* lhs,
                       llvm::Value* rhs, TypeId operand_type);
  llvm::Value* lower_binary(llvm::IRBuilder<>& builder, BinaryOp op, llvm::Value* lhs,
                            llvm::Value* rhs, TypeId lhs_type, TypeId rhs_type);
  llvm::Value* lower_cast(llvm::IRBuilder<>& builder, llvm::Value* value, TypeId from,
                          TypeId to);
  void lower_stmt(llvm::IRBuilder<>& builder, const mir::Stmt& statement);
  void lower_terminator(llvm::IRBuilder<>& builder, const mir::Terminator& terminator);
  // Table-driven exception support: runtime entry points, the personality declaration, type
  // descriptors, and the landing-pad clause typeinfo.
  void create_eh_runtime();
  // Defines the startup-boundary exception reporter used by unit initialization catches.
  void create_unit_init_reporter();
  // The runtime descriptor constant for a class or interface type (one global per TypeId).
  llvm::Constant* type_descriptor(TypeId id);
  // Allocates a zeroed class object with its refcount set; used for safety-error payloads.
  llvm::Value* emit_exception_object(llvm::IRBuilder<>& builder, TypeId class_type);
  // True when the class header flags word carries the static/immortal object bit.
  // Such objects (the preallocated OutOfMemoryException payload) are never retained or freed.
  static constexpr std::uint32_t kStaticObjectFlag = 1u << 0;
  llvm::Value* is_static_object(llvm::IRBuilder<>& builder, llvm::Value* pointer);
  // The module-global preallocated OutOfMemoryException payload (no allocation on OOM).
  llvm::Value* oom_payload_object();
  // True when `concrete` conforms (transitively) to `interface_type` in this unit.
  [[nodiscard]] bool conforms_to(TypeId concrete, TypeId interface_type) const;
  // Class tags that conform to Exception (deduplicated).
  [[nodiscard]] std::vector<TypeId> throwable_classes() const;
  // i64 tag -> runtime descriptor (null when the tag is not throwable). Unwind mode.
  llvm::Function* tag_descriptor_function();
  // i64 tag -> whether it names a throwable class. Pending mode.
  llvm::Function* throwable_tag_predicate();
  // i64 tag -> the class name string literal (or "exception").
  llvm::Function* tag_name_function();
  // Builds a runtime message (buffer, length) from a printf-style format and integer args.
  std::pair<llvm::Value*, llvm::Value*> build_message(
      llvm::IRBuilder<>& builder, const std::string& format,
      const std::vector<mir::Operand>& args);
  // Reads a class object's `message` field (String or const char*) when present.
  std::pair<llvm::Value*, llvm::Value*> exception_message_from_object(
      llvm::IRBuilder<>& builder, TypeId class_type, llvm::Value* payload);
  // (tag, payload) -> (message pointer, length); used for dynamic interface throws.
  llvm::Function* tag_message_function();
  // Win64 C ABI coercion for by-value aggregates (S17.1.R03/S17.2.R01): clang performs this
  // in its frontend because LLVM's backend lowers raw aggregate IR element-wise (an 8-byte
  // struct would go into two i32 registers instead of one). Sizes up to 8 bytes pass as an
  // integer of the same size; larger values pass by reference (byval / sret).
  enum class CAggregate : std::uint8_t {
    None,
    Int,
    IntPair,
    Sse,
    SsePair,
    IntSse,
    SseInt,
    Hfa,
    ByRef,
  };
  static constexpr bool is_value_coercion(CAggregate coercion) {
    return coercion != CAggregate::None && coercion != CAggregate::ByRef;
  }
  [[nodiscard]] bool c_abi_windows() const;
  [[nodiscard]] static std::uint64_t bytes_of(const TypeInfo& info);
  enum class SysvClass : std::uint8_t { None, Integer, Sse };
  static void merge_sysv(SysvClass& destination, SysvClass source);
  void mark_sysv(std::uint64_t offset, std::uint64_t size, SysvClass cls,
                 std::array<SysvClass, 2>& chunks, bool& memory) const;
  void classify_sysv(TypeId id, std::uint64_t base, std::array<SysvClass, 2>& chunks,
                     bool& memory) const;
  [[nodiscard]] CAggregate sysv_aggregate(TypeId id) const;
  [[nodiscard]] llvm::Type* sysv_coerce_type(TypeId id);
  bool collect_hfa(TypeId id, std::vector<TypeId>& leaves) const;
  [[nodiscard]] bool aapcs_hfa(TypeId id, std::uint32_t& count) const;
  [[nodiscard]] llvm::Type* hfa_type(TypeId id);
  [[nodiscard]] CAggregate aapcs_aggregate(TypeId id) const;
  [[nodiscard]] CAggregate c_aggregate(TypeId type_id) const;
  [[nodiscard]] llvm::Type* coerce_int_type(TypeId type_id);
  [[nodiscard]] llvm::Type* coerce_type(TypeId type_id);
  // ABI-lowering attributes must be present on the call as well as the declaration:
  // sret selects the hidden-return register (x8 on AAPCS64), and byval copies a
  // memory-class aggregate onto the callee's stack slot.
  void add_c_abi_call_attrs(llvm::CallBase* call, TypeId return_type,
                            const std::vector<TypeId>& arg_types,
                            unsigned first_index);
  // `align` is the source type's alignment; pass 0 to keep LLVM's type-derived default.
  // Aggregates lowered to `[N x i8]` (unions) otherwise get align 1 and later typed
  // loads/stores claim more, which is misaligned UB.
  llvm::AllocaInst* entry_alloca(llvm::IRBuilder<>& builder, llvm::Type* ty,
                                 std::uint32_t align = 0);
  llvm::Value* promote_vararg(llvm::IRBuilder<>& builder, llvm::Value* value, TypeId type_id);
  std::pair<llvm::Value*, llvm::Value*> load_rc_counts(llvm::IRBuilder<>& builder,
                                                       llvm::Value* pointer);
  // Atomic fetch-add of the 64-bit count at `address` when the build may run on multiple
  // threads; a plain load/add/store under --single-thread. Returns the previous count.
  // Dynamic arrays always use non-atomic RC (decision 138); this is used for shared classes.
  llvm::Value* rc_fetch_add(llvm::IRBuilder<>& builder, llvm::Value* address,
                            llvm::Value* delta);
  // Low 32 bits are the strong count; high 32 bits are the weak count.
  llvm::Value* pack_rc_counts(llvm::IRBuilder<>& builder, llvm::Value* strong,
                              llvm::Value* weak);
  llvm::BasicBlock* block_at(BlockId id);
  // Shared-class atomic counts are enabled unless the build is single-threaded.
  bool atomic_counts_ = true;
  // Set when the module emits muc_rt_gate_* calls (shared class lock/gate paths).
  bool uses_gate_runtime_ = false;
  bool uses_task_runtime_ = false;
  std::unique_ptr<llvm::DIBuilder> di_builder_;
  std::unique_ptr<DebugInfoBuilder> debug_info_builder_;
  llvm::DICompileUnit* di_compile_unit_ = nullptr;
  std::unordered_map<std::uint32_t, llvm::DIFile*> di_files_;
  std::unordered_map<std::uint32_t, llvm::DISubprogram*> di_subprograms_;
  llvm::DISubprogram* current_di_subprogram_ = nullptr;
  // DILexicalBlock per MirFunction::scopes entry for the current function; [0] is the
  // subprogram itself.
  std::vector<llvm::DIScope*> current_di_scopes_;
  const mir::MirUnit& unit_;
  const TypeTable& types_;
  const TargetInfo& target_;
  const StringInterner& interner_;
  const SourceManager& sources_;
  llvm::LLVMContext context_;
  std::unique_ptr<llvm::Module> module_;
  std::unique_ptr<llvm::TargetMachine> machine_;
  bool oversized_function_ = false;
  std::string llvm_layout_;
  OptLevel opt_ = OptLevel::O0;
  bool debug_info_ = false;
  bool mingw_windows_ = false;
  std::string error_;
  std::vector<llvm::Function*> llvm_functions_;
  const mir::MirFunction* current_function_ = nullptr;
  llvm::FunctionCallee printf_;
  llvm::FunctionCallee fflush_;
  llvm::FunctionCallee abort_;
  llvm::FunctionCallee malloc_;
  llvm::FunctionCallee free_;
  llvm::FunctionCallee memset_;
  llvm::FunctionCallee memcmp_;
  // Every heap allocation/free goes through these runtime entry points (runtime-abi.md §4).
  llvm::Function* alloc_hook_ = nullptr;
  llvm::Function* free_hook_ = nullptr;
  llvm::GlobalVariable* redzone_ = nullptr;
  // Debug allocator quarantine: freed payloads stay checked-in here for a while so a second
  // free reliably sees the cleared magic instead of memory the C allocator has reused.
  llvm::GlobalVariable* quarantine_ring_ = nullptr;
  llvm::GlobalVariable* quarantine_index_ = nullptr;
  bool debug_allocator_ = false;
  // Eager leak-report registration called from the entry wrapper before unit cleanups.
  llvm::Function* leak_report_register_ = nullptr;
  // Pending-mode exception state (`muc.exc_state`: value, tag, message, message_len,
  // pending). On task-runtime targets in pending mode the block is fetched from the
  // current task via `task_exc_state_fn_`; otherwise it is a single TLS struct global.
  llvm::StructType* exc_state_type_ = nullptr;
  llvm::GlobalVariable* exc_state_global_ = nullptr;
  llvm::Function* task_exc_state_fn_ = nullptr;
  llvm::Value* exc_state_ptr(llvm::IRBuilder<>& builder);
  llvm::Value* exc_field_address(llvm::IRBuilder<>& builder, unsigned index);
  llvm::Value* load_exc_value(llvm::IRBuilder<>& builder);
  void store_exc_value(llvm::IRBuilder<>& builder, llvm::Value* value);
  llvm::Value* load_exc_tag(llvm::IRBuilder<>& builder);
  void store_exc_tag(llvm::IRBuilder<>& builder, llvm::Value* value);
  llvm::Value* load_exc_message(llvm::IRBuilder<>& builder);
  void store_exc_message(llvm::IRBuilder<>& builder, llvm::Value* value);
  llvm::Value* load_exc_message_len(llvm::IRBuilder<>& builder);
  void store_exc_message_len(llvm::IRBuilder<>& builder, llvm::Value* value);
  llvm::Value* load_exc_pending(llvm::IRBuilder<>& builder);
  void store_exc_pending(llvm::IRBuilder<>& builder, llvm::Value* value);
  llvm::Function* retain_hook_ = nullptr;
  llvm::Function* retain_shared_hook_ = nullptr;
  llvm::Function* release_hook_ = nullptr;
  llvm::Function* weak_retain_hook_ = nullptr;
  llvm::Function* weak_release_hook_ = nullptr;
  llvm::Function* weak_upgrade_hook_ = nullptr;
  std::unordered_map<std::uint32_t, llvm::Function*> drop_functions_;
  std::unordered_map<std::uint32_t, llvm::Function*> aggregate_release_fn_;
  std::unordered_map<std::uint32_t, llvm::Function*> aggregate_retain_fn_;
  std::unordered_map<std::uint64_t, llvm::GlobalVariable*> iface_tables_;
  std::unordered_map<std::uint32_t, llvm::Function*> iface_lookup_;
  llvm::StructType* typeinfo_struct_ = nullptr;
  std::unordered_map<std::uint32_t, llvm::GlobalVariable*> typeinfo_descriptors_;
  llvm::Function* typeinfo_lookup_ = nullptr;
  std::unordered_map<std::string, llvm::GlobalVariable*> extern_globals_;
  llvm::Function* copy_hook_ = nullptr;
  llvm::Function* array_retain_hook_ = nullptr;
  std::unordered_map<std::uint32_t, llvm::Function*> delegate_thunks_;
  std::unordered_map<std::uint32_t, llvm::Function*> env_drops_;
  llvm::Function* env_release_hook_ = nullptr;
  llvm::Function* env_retain_hook_ = nullptr;
  llvm::Function* array_release_hook_ = nullptr;
  llvm::Function* array_release_struct_hook_ = nullptr;
  llvm::Function* array_release_interface_hook_ = nullptr;
  llvm::Function* bounds_hook_ = nullptr;
  llvm::Function* null_hook_ = nullptr;
  llvm::Function* current_llvm_function_ = nullptr;
  llvm::Function* llvm_entry_main_ = nullptr;
  llvm::GlobalVariable* unit_init_guard_ = nullptr;
  const std::vector<llvm::AllocaInst*>* current_slots_ = nullptr;
  llvm::Value* current_sret_ = nullptr;
  const std::vector<llvm::BasicBlock*>* current_blocks_ = nullptr;
  // Exception codegen state. The invoke destinations are set by the block loop when the
  // statement being lowered carries an unwind edge.
  llvm::BasicBlock* invoke_normal_ = nullptr;
  llvm::BasicBlock* invoke_unwind_ = nullptr;
  llvm::Function* personality_ = nullptr;
  llvm::GlobalVariable* catch_all_typeinfo_ = nullptr;
  llvm::Function* eh_throw_ = nullptr;
  llvm::Function* eh_throw_msg_ = nullptr;
  llvm::Function* eh_throw_oom_ = nullptr;
  llvm::Function* eh_rethrow_ = nullptr;
  llvm::Function* eh_resume_ = nullptr;
  llvm::Function* eh_terminate_ = nullptr;
  llvm::Function* eh_uncaught_ = nullptr;
  llvm::Function* eh_begin_catch_ = nullptr;
  llvm::Function* eh_end_catch_ = nullptr;
  llvm::Function* eh_matches_ = nullptr;
  llvm::Function* eh_exception_type_ = nullptr;
  llvm::StructType* eh_descriptor_type_ = nullptr;
  llvm::GlobalVariable* oom_payload_ = nullptr;
  llvm::Function* tag_descriptor_fn_ = nullptr;
  llvm::Function* throwable_tag_fn_ = nullptr;
  llvm::Function* tag_name_fn_ = nullptr;
  llvm::Function* tag_message_fn_ = nullptr;
  std::uint32_t message_buffer_counter_ = 0;
  std::unordered_map<std::uint32_t, llvm::Constant*> type_descriptors_;
};

}  // namespace codegen_detail
}  // namespace muc
