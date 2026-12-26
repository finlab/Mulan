// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.mem;
use std.fiber;

// std.thread — OS threads for blocking FFI, thread affinity, and explicit host threads
// (sync-api §6, 16 S16.6.R02). Each spawned thread hosts its own runtime root task so its
// body may use `para`/FiberGroup and the blocking primitives.

extern byte* muc_rt_thread_spawn(byte* entry, void* argument, byte* release);
extern int muc_rt_thread_join(void* handle, void** out_type, void** out_payload,
                              void** out_drop);
extern int muc_rt_thread_is_finished(void* handle);
extern ulong muc_rt_thread_current_id();
extern void muc_rt_exception_release(void* payload, void* drop);
extern void muc_rt_task_terminate();
extern const char* muc_rt_descriptor_name(void* descriptor);
extern ulong muc_rt_descriptor_name_len(void* descriptor);
extern void muc_rt_thread_set_spawn_options(byte* name, isize name_len, isize stack_size);
extern void muc_rt_thread_detach(void* handle);
extern ulong muc_rt_thread_id_of(void* handle);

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

// Portable thread spawn options (stage B2): name is copied and applied to the OS thread
// where the platform supports it; stack_size 0 selects the OS default.
public struct ThreadOptions {
public:
    public String name;
    public isize stack_size;

    public ThreadOptions() {
        name = "";
        stack_size = 0;
    }

    public ThreadOptions(String name, isize stack_size) {
        this.name = name;
        this.stack_size = stack_size;
    }
}

public class Thread<T>
    where T: sendable(T) & movable(T) & (is_value(T) | is_reference(T)) {
private:
    byte* __handle;
    __FiberSlot<T> __cell;
    String __name;

    private Thread(byte* handle, __FiberSlot<T> cell, String name) {
        __handle = handle;
        __cell = cell;
        __name = name;
    }

public:
    // SAFETY: `handle` must be a live OS thread handle returned by `__thread_spawn_raw`,
    // `cell` the shared result slot created for it; both ownerships transfer.
    public static Thread<T> __from_raw(byte* handle, __FiberSlot<T> cell, String name) {
        // SAFETY: the caller transfers one live OS thread handle and result cell.
        unsafe { return Thread<T>(handle, cell, name); }
    }

    public ~Thread() {
        if __handle != null {
            // Last alias released without join: detach (the OS thread keeps running and
            // the runtime releases its record when it exits; the thread's body closure
            // keeps the result cell alive until then).
            // SAFETY: `__handle` is a live OS thread handle owned by this Thread.
            unsafe { muc_rt_thread_detach(__handle as void*); }
            __handle = null;
        }
    }

    public bool is_finished() const {
        if __handle == null { return true; }
        int finished = 0;
        // SAFETY: `__handle` is a live thread handle owned by this Thread.
        unsafe { finished = muc_rt_thread_is_finished(__handle as void*); }
        return finished != 0;
    }

    public void detach() {
        if __handle == null { return; }
        // SAFETY: `__handle` is a live OS thread handle owned by this Thread.
        unsafe { muc_rt_thread_detach(__handle as void*); }
        __handle = null;
        // The thread body closure keeps its own reference to the result cell until it
        // finishes, so dropping this one here never frees storage the thread still writes.
        __cell = null;
    }

    public ThreadId id() const {
        if __handle == null { throw InvalidOperationException(); }
        ulong raw = 0;
        // SAFETY: `__handle` is a live OS thread handle owned by this Thread.
        unsafe { raw = muc_rt_thread_id_of(__handle as void*); }
        return ThreadId(raw);
    }

    public String name() const {
        return __name;
    }

    public Result<T, JoinError> join() {
        if __handle == null { throw InvalidOperationException(); }
        void* exception_type = null;
        void* exception_payload = null;
        void* exception_drop = null;
        int status = 0;
        // A non-OK status leaves the handle and result cell owned by this Thread (the
        // thread may still be running); only a successful join clears them below.
        // SAFETY: `__handle` is the live OS thread handle owned by this Thread.
        unsafe {
            status = muc_rt_thread_join(__handle as void*, &exception_type,
                                        &exception_payload, &exception_drop);
        }
        if status != 0 {
            throw InvalidOperationException();
        }
        __handle = null;
        if exception_payload != null {
            __cell = null;
            JoinError error = JoinError.__from_record(exception_type, exception_payload,
                                                      exception_drop);
            return Err(move error);
        }
        T value = __cell.__take();
        __cell = null;
        return Ok(move value);
    }
}

// Compiler builtin: spawn `body` on a new OS thread; `result` is raw storage constructed by
// the thread entry on success. Returns null when the OS thread could not be created.
public builtin byte* __thread_spawn_raw<T>(delegate () => T body, T* result);

public Thread<T> spawn<T>(delegate () => T body)
    where T: sendable(T) & movable(T) & (is_value(T) | is_reference(T)) {
    __FiberSlot<T> cell = __FiberSlot<T>();
    // The wrapper's result channel is the cell's trivial `int` word; the payload is moved
    // into the cell by the thread body closure, which also keeps the cell alive until the
    // thread finishes (detach/drop can release the handle's reference safely).
    byte* handle = __thread_spawn_raw<int>(lambda [cell, body] () => {
        T value = body();
        cell.__store(move value);
        return 0;
    }, cell.__channel_slot());
    if handle == null { throw ThreadStartException(); }
    return Thread<T>.__from_raw(handle, cell, "");
}

public Thread<T> spawn<T>(ThreadOptions options, delegate () => T body)
    where T: sendable(T) & movable(T) & (is_value(T) | is_reference(T)) {
    __FiberSlot<T> cell = __FiberSlot<T>();
    byte* handle = null;
    try {
        // SAFETY: option bytes are read only during this spawn call; runtime copies them.
        unsafe {
            muc_rt_thread_set_spawn_options(options.name.__bytes_data(),
                                            options.name.length(), options.stack_size);
        }
        handle = __thread_spawn_raw<int>(lambda [cell, body] () => {
            T value = body();
            cell.__store(move value);
            return 0;
        }, cell.__channel_slot());
    } catch (Exception error) {
        // SAFETY: the thread was not started; reset pending options.
        unsafe { muc_rt_thread_set_spawn_options(null, 0, 0); }
        throw;
    }
    if handle == null {
        // SAFETY: the thread was not started; reset pending options.
        unsafe { muc_rt_thread_set_spawn_options(null, 0, 0); }
        throw ThreadStartException();
    }
    return Thread<T>.__from_raw(handle, cell, options.name);
}

public ThreadId current_id() {
    ulong raw = 0;
    // SAFETY: runtime query of the current OS thread id.
    unsafe { raw = muc_rt_thread_current_id(); }
    return ThreadId(raw);
}
