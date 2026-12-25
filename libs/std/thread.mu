// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.mem;

// std.thread — OS threads for blocking FFI, thread affinity, and explicit host threads
// (sync-api §6, 16 S16.6.R02). Each spawned thread hosts its own runtime root task so its
// body may use `para`/TaskGroup and the blocking primitives.

extern byte* muc_rt_thread_spawn(byte* entry, void* argument, byte* release);
extern int muc_rt_thread_join(void* handle, void** out_type, void** out_payload,
                              void** out_drop);
extern int muc_rt_thread_is_finished(void* handle);
extern ulong muc_rt_thread_current_id();
extern void muc_rt_exception_release(void* payload, void* drop);
extern void muc_rt_task_terminate();
extern const char* muc_rt_descriptor_name(void* descriptor);
extern ulong muc_rt_descriptor_name_len(void* descriptor);

public struct ThreadId {
private:
    ulong id;

public:
    public ThreadId(ulong raw) {
        id = raw;
    }

    public ulong value() const {
        return id;
    }

    public static bool operator==(const ref ThreadId a, const ref ThreadId b) {
        return a.id == b.id;
    }

    public static bool operator!=(const ref ThreadId a, const ref ThreadId b) {
        return a.id != b.id;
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

public nocopy struct JoinHandle<T>
    where T: sendable(T) & movable(T) & (is_value(T) | is_reference(T)) {
private:
    byte* __handle;
    T* __result;

    private JoinHandle(byte* handle, T* result) {
        __handle = handle;
        __result = result;
    }

    private void __discard() {
        if __result != null {
            // SAFETY: no result was constructed on the error path; release raw storage.
            unsafe { free_object<T>(__result); }
            __result = null;
        }
    }

public:
    // SAFETY: `handle` must be a live OS thread handle returned by `__thread_spawn_raw`
    // and `result` the raw slot allocated for its result; both ownerships transfer.
    public static JoinHandle<T> __from_raw(byte* handle, T* result) {
        return JoinHandle<T>(handle, result);
    }

    public JoinHandle(move JoinHandle<T> other) {
        __handle = other.__handle;
        __result = other.__result;
        other.__handle = null;
        other.__result = null;
    }

    public void operator=(move JoinHandle<T> other) {
        if (&other == this) { return; }
        if __handle != null {
            // SAFETY: an unjoined handle cannot be overwritten.
            unsafe { muc_rt_task_terminate(); }
        }
        __discard();
        __handle = other.__handle;
        __result = other.__result;
        other.__handle = null;
        other.__result = null;
    }

    public ~JoinHandle() {
        if __handle != null {
            // SAFETY: runtime abort for an OS thread handle destroyed without join.
            unsafe { muc_rt_task_terminate(); }
        }
        __discard();
    }

    public bool is_finished() const {
        if __handle == null { return true; }
        int finished = 0;
        // SAFETY: `__handle` is a live thread handle owned by this JoinHandle.
        unsafe { finished = muc_rt_thread_is_finished(__handle as void*); }
        return finished != 0;
    }

    public Result<T, JoinError> join() {
        if __handle == null { throw InvalidOperationException(); }
        void* exception_type = null;
        void* exception_payload = null;
        void* exception_drop = null;
        int status = 0;
        // A non-OK status leaves the handle and result slot owned by this JoinHandle (the
        // thread may still be running); only a successful join clears them below.
        // SAFETY: `__handle` is the live OS thread handle owned by this JoinHandle.
        unsafe {
            status = muc_rt_thread_join(__handle as void*, &exception_type,
                                        &exception_payload, &exception_drop);
        }
        if status != 0 {
            throw InvalidOperationException();
        }
        __handle = null;
        if exception_payload != null {
            __discard();
            JoinError error = JoinError.__from_record(exception_type, exception_payload,
                                                      exception_drop);
            return Err(move error);
        }
        T* slot = __result;
        __result = null;
        // SAFETY: result constructed by thread entry; move out, destroy source, free storage.
        unsafe {
            T value = move *slot;
            destroy_at<T>(slot);
            free_object<T>(slot);
            return Ok(move value);
        }
    }
}

// Compiler builtin: spawn `body` on a new OS thread; `result` is raw storage constructed by
// the thread entry on success. Returns null when the OS thread could not be created.
public builtin byte* __thread_spawn_raw<T>(delegate () => T body, T* result);

public JoinHandle<T> spawn<T>(delegate () => T body)
    where T: sendable(T) & movable(T) & (is_value(T) | is_reference(T)) {
    T* slot = null;
    // SAFETY: alloc_object returns raw storage aligned for T; the thread entry constructs it.
    unsafe { slot = alloc_object<T>(); }
    if slot == null { throw OutOfMemoryException(); }
    byte* handle = null;
    try {
        handle = __thread_spawn_raw<T>(body, slot);
    } catch (Exception error) {
        // SAFETY: the thread was not started; release the unconsumed result storage.
        unsafe { free_object<T>(slot); }
        throw;
    }
    if handle == null {
        // SAFETY: the thread was not started; release the unconsumed result storage.
        unsafe { free_object<T>(slot); }
        throw ThreadStartException();
    }
    return JoinHandle<T>.__from_raw(handle, slot);
}

public ThreadId current_id() {
    ulong raw = 0;
    // SAFETY: runtime query of the current OS thread id.
    unsafe { raw = muc_rt_thread_current_id(); }
    return ThreadId(raw);
}
