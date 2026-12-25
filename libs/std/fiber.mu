// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.rc;
use std.atomic;
use std.mem;
use std.time;

// std.fiber — structured concurrency for M:N fiber tasks (sync-api §7, 16 S16.6).
//
// `FiberGroup` owns a runtime task list; `spawn` lowers to a compiler-generated task entry
// wrapper (so uncaught exceptions are captured at the task boundary) and `join` consumes the
// list, aggregating all boundary exception records into `FiberGroupError`. Cancellation is
// cooperative and shared through `CancellationToken`.

extern int muc_task_list_create(void** out_list);
extern int muc_task_list_join_all(void* list, void** out_records, isize* out_count);
extern void muc_task_exceptions_free(void* records);
extern void muc_task_yield();
extern void muc_rt_exception_release(void* payload, void* drop);
extern void muc_rt_task_terminate();
extern const char* muc_rt_descriptor_name(void* descriptor);
extern ulong muc_rt_descriptor_name_len(void* descriptor);

internal struct __FiberTaskException {
    void* type_descriptor;
    void* payload;
    void* drop;
}

extern int muc_task_join(void* task, __FiberTaskException* out_exception);
extern int muc_task_is_finished(void* task);
extern void muc_task_cancel(void* task);
extern void muc_task_detach(void* task);
extern int muc_task_blocking_join(void* job, __FiberTaskException* out_exception);
extern int muc_task_blocking_is_finished(void* job);
extern void muc_task_blocking_detach(void* job);

// Wait-word descriptor matching the runtime's `MucWaitWord` layout (runtime-abi 8.3).
internal struct __WaitWord {
    void* address;
    uint expected;
}

extern int muc_rt_wait_many(void* words, isize count, long timeout_ns, uint* cancel_word, isize* out_index);
extern uint* muc_task_finish_word(void* task);
extern uint* muc_task_blocking_finish_word(void* job);

// Per-execution-context task-local slot (runtime-abi 8.3; 16 S16.5.R02).
extern byte* muc_task_local_get();
extern void muc_task_local_set(byte* context);

internal struct __TaskExceptionRecord {
    void* type_descriptor;
    void* payload;
    void* drop;
}

// Copyable value handle over a shared atomic cancellation flag.
public struct CancellationToken {
private:
    Arc<Atomic<bool>> state;

public:
    public CancellationToken() {
        state = Arc<Atomic<bool>>(Atomic<bool>(false));
    }

    public bool is_cancelled() const {
        return state.value().load(MemoryOrder.Acquire);
    }

    public void cancel() const {
        state.value().store(true, MemoryOrder.Release);
    }
}

public const class FiberLimitException : Exception {
public:
    public FiberLimitException() {
    }
}

public const class JoinError : IFormattable {
private:
    void* __type_descriptor;
    void* __payload;
    void* __drop;

    private JoinError(void* type_descriptor, void* payload, void* drop) {
        __type_descriptor = type_descriptor;
        __payload = payload;
        __drop = drop;
    }

public:
    public JoinError() {
        __type_descriptor = null;
        __payload = null;
        __drop = null;
    }

    public bool has_exception() const {
        return __payload != null;
    }

    public String exception_type_name() const {
        if __payload == null { return ""; }
        // SAFETY: the descriptor is a live compiler-emitted static descriptor for as long as this error owns the captured payload; its name is an immortal static C string.
        unsafe {
            const char* name = muc_rt_descriptor_name(__type_descriptor);
            const ulong length = muc_rt_descriptor_name_len(__type_descriptor);
            return String.__from_static(name, length as isize);
        }
    }

    public String describe() const {
        if not this.has_exception() { return "thread join failed"; }
        return f"thread join failed: uncaught {this.exception_type_name()}";
    }

    public String to_string() const {
        return this.describe();
    }

    // SAFETY: `payload` is one boundary exception reference transferred from the thread
    // task; ownership moves to the returned error.
    public static JoinError __from_record(void* type_descriptor, void* payload,
                                          void* drop) {
        return new JoinError(type_descriptor, payload, drop);
    }

    public ~JoinError() {
        // SAFETY: this error owns the one exception payload reference and its drop hook.
        unsafe { muc_rt_exception_release(__payload, __drop); }
    }
}

public const class FiberGroupError : IFormattable {
private:
    void* __records;
    isize __count;

    private FiberGroupError(void* records, isize count) {
        __records = records;
        __count = count;
    }

public:
    public FiberGroupError() {
        __records = null;
        __count = 0;
    }

    // SAFETY: `records` is an array of `count` exception records allocated by the task
    // runtime; ownership transfers to the returned error.
    public static FiberGroupError __from_records(void* records, isize count) {
        return new FiberGroupError(records, count);
    }

    public isize length() const {
        return __count;
    }

    public bool is_empty() const {
        return __count == 0;
    }

    public String exception_type_name(isize index) const {
        if index < 0 or index >= __count { throw IndexException(); }
        // SAFETY: a non-empty error owns exactly __count runtime records; each record's descriptor is a live compiler-emitted static descriptor with an immortal name.
        unsafe {
            __TaskExceptionRecord* entries = __records as __TaskExceptionRecord*;
            const char* name = muc_rt_descriptor_name(entries[index].type_descriptor);
            const ulong length = muc_rt_descriptor_name_len(entries[index].type_descriptor);
            return String.__from_static(name, length as isize);
        }
    }

    public String describe() const {
        if __count <= 0 { return "task group failed"; }
        if __count == 1 { return f"task group failed: uncaught {this.exception_type_name(0)}"; }
        return f"task group failed: {__count} uncaught exceptions (first: {this.exception_type_name(0)})";
    }

    public String to_string() const {
        return this.describe();
    }

    public ~FiberGroupError() {
        if __records != null {
            // SAFETY: runtime records; release each payload via drop then free the array.
            unsafe {
                __TaskExceptionRecord* entries = __records as __TaskExceptionRecord*;
                isize i = 0;
                while i < __count {
                    muc_rt_exception_release(entries[i].payload, entries[i].drop);
                    i += 1;
                }
                muc_task_exceptions_free(__records);
            }
        }
    }
}

// Compiler builtin: spawn `body` on the runtime task list `list` (the callee builds a
// boundary-wrapped task entry and captures `body` by value).
public builtin bool __task_group_spawn(byte* list, delegate () => void body);

public class FiberGroup {
private:
    byte* __list;
    CancellationToken __token;
    bool __joined;

    public FiberGroup() {
        __list = null;
        __joined = false;
        __token = CancellationToken();
        void* created = null;
        // SAFETY: `created` is an out-parameter for the runtime task list handle.
        unsafe {
            const int status = muc_task_list_create(&created);
            if status != 0 { throw OutOfMemoryException(); }
        }
        // SAFETY: on success the runtime returned a live opaque task list handle.
        unsafe { __list = created as byte*; }
    }

public:
    public void spawn(delegate () => void body) {
        const bool spawned = __task_group_spawn(__list, body);
        if not spawned { throw new FiberLimitException(); }
    }

    public Result<Void, FiberGroupError> join() {
        if __joined { throw InvalidOperationException(); }
        void* records = null;
        isize count = 0;
        int status = 0;
        // SAFETY: `__list` is the live runtime list; join consumes and releases it.
        unsafe {
            status = muc_task_list_join_all(__list as void*, &records, &count);
        }
        __list = null;
        __joined = true;
        if status != 0 { throw InvalidOperationException(); }
        if count > 0 {
            FiberGroupError error = FiberGroupError.__from_records(records, count);
            return Err(move error);
        }
        return Ok(Void());
    }

    public void cancel() {
        __token.cancel();
    }

    public CancellationToken token() const {
        return __token;
    }

    public ~FiberGroup() {
        if not __joined {
            // SAFETY: runtime abort for a FiberGroup destroyed without join.
            unsafe { muc_rt_task_terminate(); }
        }
    }
}

public void yield() {
    // SAFETY: runtime cooperative yield; a no-op outside a task/root context.
    unsafe { muc_task_yield(); }
}

// ---- Fiber<T> handle (stage B1) ----

public class Fiber<T> where T: sendable(T) & movable(T) & (is_value(T) | is_reference(T)) {
private:
    byte* __handle;
    T* __slot;
    int __kind;  // 0 = M:N task handle, 1 = blocking offload job handle

    private Fiber(byte* handle, T* slot, int kind) {
        __handle = handle;
        __slot = slot;
        __kind = kind;
    }

    private void __discard() {
        if __slot != null {
            // SAFETY: no result was constructed on the exception/detach path.
            unsafe { free_object<T>(__slot); }
            __slot = null;
        }
    }

public:
    // SAFETY: `handle` must be a live task handle returned by `__fiber_spawn_raw` and
    // `slot` the raw result storage allocated for it; both ownerships transfer.
    public static Fiber<T> __from_raw(byte* handle, T* slot) {
        // SAFETY: the caller transfers one live task handle and result slot to this Fiber.
        unsafe { return Fiber<T>(handle, slot, 0); }
    }

    public static Fiber<T> __from_blocking_raw(byte* job, T* slot) {
        // SAFETY: the caller transfers one live blocking job handle and result slot.
        unsafe { return Fiber<T>(job, slot, 1); }
    }

    // Completion word (0 while running, 1 once finished) used by race/timeout waits.
    public uint* __finish_word() const {
        if __handle == null { return null; }
        if __kind == 1 {
            // SAFETY: `__handle` is a live blocking job handle owned by this Fiber.
            unsafe { return muc_task_blocking_finish_word(__handle as void*) as uint*; }
        }
        // SAFETY: `__handle` is a live task handle owned by this Fiber.
        unsafe { return muc_task_finish_word(__handle as void*) as uint*; }
    }

    public bool is_finished() const {
        if __handle == null { return true; }
        int finished = 0;
        if __kind == 1 {
            // SAFETY: `__handle` is a live blocking job handle owned by this Fiber.
            unsafe { finished = muc_task_blocking_is_finished(__handle as void*); }
        } else {
            // SAFETY: `__handle` is a live task handle owned by this Fiber.
            unsafe { finished = muc_task_is_finished(__handle as void*); }
        }
        return finished != 0;
    }

    public void cancel() const {
        if __handle == null or __kind != 0 { return; }
        // SAFETY: `__handle` is a live task handle owned by this Fiber.
        unsafe { muc_task_cancel(__handle as void*); }
    }

    public void detach() {
        if __handle == null { return; }
        if __kind == 1 {
            // SAFETY: `__handle` is a live blocking job handle owned by this Fiber.
            unsafe { muc_task_blocking_detach(__handle as void*); }
        } else {
            // SAFETY: `__handle` is a live task handle; detach hands the record to the runtime.
            unsafe { muc_task_detach(__handle as void*); }
        }
        __handle = null;
        __discard();
    }

    public Result<T, JoinError> join() {
        if __handle == null { throw InvalidOperationException(); }
        __FiberTaskException record = __FiberTaskException();
        int status = 0;
        if __kind == 1 {
            // SAFETY: `__handle` is the live blocking job handle owned by this Fiber.
            unsafe { status = muc_task_blocking_join(__handle as void*, &record); }
        } else {
            // SAFETY: `__handle` is the live task handle owned by this Fiber; join consumes it.
            unsafe { status = muc_task_join(__handle as void*, &record); }
        }
        if status != 0 { throw InvalidOperationException(); }
        __handle = null;
        if record.payload != null {
            __discard();
            return Err(JoinError.__from_record(record.type_descriptor, record.payload,
                                               record.drop));
        }
        T* slot = __slot;
        __slot = null;
        // SAFETY: result constructed by task entry; move out, destroy source, free storage.
        unsafe {
            T value = move *slot;
            destroy_at<T>(slot);
            free_object<T>(slot);
            return Ok(move value);
        }
    }

    public ~Fiber() {
        if __handle != null {
            // Unjoined last alias: request cancel + detach without blocking; the runtime
            // releases the task record when it finishes.
            if __kind == 0 {
                // SAFETY: `__handle` is a live task handle owned by this Fiber.
                unsafe { muc_task_cancel(__handle as void*); }
                // SAFETY: detach transfers the task record ownership to the runtime.
                unsafe { muc_task_detach(__handle as void*); }
            } else {
                // SAFETY: `__handle` is a live blocking job handle owned by this Fiber.
                unsafe { muc_task_blocking_detach(__handle as void*); }
            }
            __handle = null;
        }
        __discard();
    }
}

// Compiler builtin: spawn `body` on the M:N task runtime; `result` is raw storage
// constructed by the task entry on success. Returns the opaque task handle.
public builtin byte* __fiber_spawn_raw<T>(delegate () => T body, T* result);

public Fiber<T> spawn<T>(delegate () => T body)
    where T: sendable(T) & movable(T) & (is_value(T) | is_reference(T)) {
    T* slot = null;
    // SAFETY: alloc_object returns raw storage aligned for T; the task entry constructs it.
    unsafe { slot = alloc_object<T>(); }
    if slot == null { throw OutOfMemoryException(); }
    byte* handle = null;
    try {
        handle = __fiber_spawn_raw<T>(body, slot);
    } catch (Exception error) {
        // SAFETY: the task was not started; release the unconsumed result storage.
        unsafe { free_object<T>(slot); }
        throw;
    }
    return Fiber<T>.__from_raw(handle, slot);
}

// Compiler builtin: submit `body` to the runtime blocking offload pool; `result` is raw
// storage constructed by the job entry on success. Returns the opaque job handle.
public builtin byte* __fiber_blocking_spawn_raw<T>(delegate () => T body, T* result);

// Runs `body` on the runtime blocking offload pool (for blocking FFI / OS calls that
// would otherwise stall a carrier task) and returns a Fiber<T> handle over the job.
public Fiber<T> blocking<T>(delegate () => T body)
    where T: sendable(T) & movable(T) & (is_value(T) | is_reference(T)) {
    T* slot = null;
    // SAFETY: alloc_object returns raw storage aligned for T; the job entry constructs it.
    unsafe { slot = alloc_object<T>(); }
    if slot == null { throw OutOfMemoryException(); }
    byte* job = null;
    try {
        job = __fiber_blocking_spawn_raw<T>(body, slot);
    } catch (Exception error) {
        // SAFETY: the job was not started; release the unconsumed result storage.
        unsafe { free_object<T>(slot); }
        throw;
    }
    if job == null {
        // SAFETY: the job was not started; release the unconsumed result storage.
        unsafe { free_object<T>(slot); }
        throw OutOfMemoryException();
    }
    return Fiber<T>.__from_blocking_raw(job, slot);
}

// Waits until any fiber in `fibers` finishes; returns the MUC_WAIT_* status and, on OK,
// the finished fiber index. Throws InvalidOperationException for an empty array or a
// detached/joined handle.
private int __wait_any_finished<T>(Fiber<T>[] fibers, long timeout_ns, isize* out_index)
    where T: sendable(T) & movable(T) & (is_value(T) | is_reference(T)) {
    // SAFETY: out_index is a live caller-owned out-parameter (non-null at every call site).
    unsafe { *out_index = -1; }
    const isize count = fibers.length();
    if count <= 0 { return 2; }
    __WaitWord* words = null;
    // SAFETY: alloc_object_array returns `count` raw value slots for __WaitWord.
    unsafe { words = alloc_object_array<__WaitWord>(count); }
    if words == null { throw OutOfMemoryException(); }
    isize i = 0;
    while i < count {
        uint* word = fibers[i].__finish_word();
        if word == null {
            // SAFETY: release the word array allocated above.
            unsafe { free_object_array<__WaitWord>(words, count); }
            throw InvalidOperationException();
        }
        // SAFETY: words[i] is within the `count` allocated slots.
        unsafe {
            words[i].address = word as void*;
            words[i].expected = 0u;
        }
        i += 1;
    }
    int status = 0;
    isize index = 0;
    // SAFETY: words points at `count` live wait words; the runtime unlinks its registrations before returning.
    unsafe { status = muc_rt_wait_many(words as void*, count, timeout_ns, null, &index); }
    // SAFETY: release the word array allocated above.
    unsafe { free_object_array<__WaitWord>(words, count); }
    // SAFETY: out_index is a live caller-owned out-parameter (non-null at every call site).
    unsafe { if status == 0 { *out_index = index; } }
    return status;
}

// Joins every fiber in order and returns the results in the same order. The first
// JoinError is returned after all fibers were joined (later errors are dropped).
public Result<T[], JoinError> join_all<T>(Fiber<T>[] fibers)
    where T: sendable(T) & movable(T) & (is_value(T) | is_reference(T)) {
    GrowableBuffer<T> results = GrowableBuffer<T>();
    JoinError first = null;
    isize i = 0;
    while i < fibers.length() {
        Result<T, JoinError> r = fibers[i].join();
        if r.is_ok() {
            T value = (move r).unwrap();
            results.push_back(move value);
        } else if first == null {
            first = (move r).unwrap_error();
        }
        i += 1;
    }
    if first != null { return Err(move first); }
    return Ok((move results).into_array());
}

// Waits for the first fiber in `fibers` to finish and joins it; the remaining fibers are
// cancelled and detached (their results are discarded).
public Result<T, JoinError> race<T>(Fiber<T>[] fibers)
    where T: sendable(T) & movable(T) & (is_value(T) | is_reference(T)) {
    isize winner = -1;
    const int status = __wait_any_finished<T>(fibers, -1L, &winner);
    if status != 0 { throw InvalidOperationException(); }
    isize i = 0;
    while i < fibers.length() {
        if i != winner {
            fibers[i].cancel();
            fibers[i].detach();
        }
        i += 1;
    }
    return fibers[winner].join();
}

// Waits up to `limit` for `fiber` to finish: Ok(Some(v)) when it finished with a value,
// Ok(None) when the deadline elapsed first (the fiber is untouched and still owned by the
// caller), Err(JoinError) when it finished with an uncaught exception.
public Result<Option<T>, JoinError> timeout<T>(Fiber<T> fiber, Duration limit)
    where T: sendable(T) & movable(T) & (is_value(T) | is_reference(T)) {
    uint* word = fiber.__finish_word();
    if word == null { throw InvalidOperationException(); }
    __WaitWord wait = __WaitWord();
    wait.address = word as void*;
    wait.expected = 0u;
    long timeout_ns = limit.as_nanoseconds();
    if timeout_ns < 0 { timeout_ns = 0; }
    isize index = 0;
    int status = 0;
    // SAFETY: `wait` addresses the live finish word owned by the fiber handle.
    unsafe { status = muc_rt_wait_many((&wait) as void*, 1, timeout_ns, null, &index); }
    if status == 1 { return Ok(None); }
    if status != 0 { throw InvalidOperationException(); }
    Result<T, JoinError> joined = fiber.join();
    if joined.is_err() { return Err((move joined).unwrap_error()); }
    return Ok(Some((move joined).unwrap()));
}

// Spawns one fiber per item running `body(item)` and joins them in item order; returns the
// results in order, or the first JoinError after every fiber was joined.
public Result<R[], JoinError> parallel_map<A, R>(A[] items, delegate (A) => R body)
    where A: sendable(A) & copyable(A) & movable(A) & (is_value(A) | is_reference(A)),
          R: sendable(R) & movable(R) & (is_value(R) | is_reference(R)) {
    const isize count = items.length();
    Fiber<R>[] fibers = new Fiber<R>[count];
    isize i = 0;
    while i < count {
        A item = items[i];
        Fiber<R> fiber = spawn<R>(lambda [item, body] () => body(item));
        fibers[i] = fiber;
        i += 1;
    }
    GrowableBuffer<R> results = GrowableBuffer<R>();
    JoinError first = null;
    isize j = 0;
    while j < count {
        Result<R, JoinError> r = fibers[j].join();
        if r.is_ok() {
            R value = (move r).unwrap();
            results.push_back(move value);
        } else if first == null {
            first = (move r).unwrap_error();
        }
        j += 1;
    }
    if first != null { return Err(move first); }
    return Ok((move results).into_array());
}

// ---- Task-local context (stage B6) ----
// The runtime keeps one opaque `byte*` context slot per execution context (each `spawn`
// fiber, `blocking` job, `std.thread` root and the main root task). The slot starts null
// for every spawned task (a child never inherits its creator's context), follows its
// task across carrier migration, and is not shared with other tasks.

// Current task's context pointer (null when unset).
public byte* task_local() {
    // SAFETY: runtime read of the current execution context's task-local slot.
    unsafe { return muc_task_local_get(); }
}

// Replaces the current task's context pointer (no ownership transfer: the slot holds a
// borrowed pointer and task completion does not drop anything).
public void set_task_local(byte* context) {
    // SAFETY: runtime write of the current execution context's task-local slot.
    unsafe { muc_task_local_set(context); }
}

// Scoped task-local override: installs `context` for the scope and restores the value
// observed before the scope on destruction, including while unwinding an exception.
// Moving the scope transfers the restore duty to the destination.
public nocopy struct TaskLocalScope {
private:
    byte* __previous;
    bool __active;

    private void __restore() {
        if __active {
            __active = false;
            set_task_local(__previous);
        }
    }

public:
    public TaskLocalScope(byte* context) {
        __previous = task_local();
        __active = true;
        set_task_local(context);
    }

    public TaskLocalScope(move TaskLocalScope other) {
        __previous = other.__previous;
        __active = other.__active;
        other.__active = false;
    }

    public void operator=(move TaskLocalScope other) {
        if &other == this { return; }
        __restore();
        __previous = other.__previous;
        __active = other.__active;
        other.__active = false;
    }

    public ~TaskLocalScope() {
        __restore();
    }
}
