// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.rc;
use std.atomic;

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
