// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.mem;
use std.sync;

// std.channel — bounded MPMC message channel (sync-api §5, 16 S16.4).
//
// The ring storage owns `capacity` raw slots and is protected by a Mutex; senders and
// receivers block on two Condvars while holding the mutex, so the operations linearize on
// the channel state. Slots are constructed only when enqueued and destroyed on dequeue or
// channel destruction. The payload only needs `sendable(T)`; by-value send/receive uses
// copy for copyable-only types and move when the type is movable.

public const struct SendError<T> : IFormattable {
    public const T value;

    public String describe() const {
        return "channel send failed: closed";
    }

    public String to_string() const {
        return this.describe();
    }
}

public variant TrySendError<T> {
    Full T;
    Closed T;
}

public extend TrySendError<T> {
    String to_string() const {
        return match this {
            TrySendError<T>.Full(_): "channel send failed: full";
            TrySendError<T>.Closed(_): "channel send failed: closed";
        };
    }
}

public String describe<T>(const ref TrySendError<T> error) {
    return error.to_string();
}

public const struct ReceiveError : IFormattable {
    public String describe() const {
        return "channel receive failed: closed";
    }

    public String to_string() const {
        return this.describe();
    }
}

public enum TryReceiveError {
    Empty,
    Closed,
}

public extend TryReceiveError {
    String to_string() const {
        return match this {
            TryReceiveError.Empty: "channel receive failed: empty";
            TryReceiveError.Closed: "channel receive failed: closed";
        };
    }
}

public String describe(TryReceiveError error) {
    return error.to_string();
}

internal struct ChannelState<T> {
    public T* buffer;
    public isize capacity;
    public isize head;
    public isize length;
    public bool closed;

    public ChannelState(T* buffer_arg, isize capacity_arg) {
        buffer = buffer_arg;
        capacity = capacity_arg;
        head = 0;
        length = 0;
        closed = false;
    }
}

// Ordered constraint overloads: movable types are moved, copyable-only types are copied.
// `source` points to a caller-owned local value that is safe to consume here.

/// # Safety
/// `slot` must point to uninitialized storage for one `T`; `source` must be a live `T`.
internal unsafe void __channel_store<T>(T* slot, T* source) where T: movable(T) {
    // SAFETY: caller provides raw storage and a live source; move hook consumes the source.
    unsafe { construct_at<T>(slot, move *source); }
}

/// # Safety
/// `slot` must point to uninitialized storage for one `T`; `source` must be a live `T`.
internal unsafe void __channel_store<T>(T* slot, T* source) where T: copyable(T) {
    // SAFETY: caller provides raw storage and a live source; copy constructor initializes it.
    unsafe { construct_at<T>(slot, *source); }
}

/// # Safety
/// `source` must point to a live `T` owned by the caller.
internal unsafe Result<Void, SendError<T>> __channel_send_closed<T>(T* source)
    where T: movable(T) {
    // SAFETY: the caller transfers ownership of the pointee into the error value.
    unsafe {
        SendError<T> error = { move *source };
        return Err(move error);
    }
}

/// # Safety
/// `source` must point to a live `T` owned by the caller.
internal unsafe Result<Void, SendError<T>> __channel_send_closed<T>(T* source)
    where T: copyable(T) {
    // SAFETY: copy the pointee into the error value; the source remains owned by the caller.
    unsafe {
        SendError<T> error = { *source };
        return Err(error);
    }
}

/// # Safety
/// `source` must point to a live `T` owned by the caller.
internal unsafe Result<Void, TrySendError<T>> __channel_try_closed<T>(T* source)
    where T: movable(T) {
    // SAFETY: the caller transfers ownership of the pointee into the error variant.
    unsafe {
        TrySendError<T> error = TrySendError<T>.Closed(move *source);
        return Err(move error);
    }
}

/// # Safety
/// `source` must point to a live `T` owned by the caller.
internal unsafe Result<Void, TrySendError<T>> __channel_try_closed<T>(T* source)
    where T: copyable(T) {
    // SAFETY: copy the pointee into the error variant; the source remains owned by the caller.
    unsafe {
        TrySendError<T> error = TrySendError<T>.Closed(*source);
        return Err(error);
    }
}

/// # Safety
/// `source` must point to a live `T` owned by the caller.
internal unsafe Result<Void, TrySendError<T>> __channel_try_full<T>(T* source)
    where T: movable(T) {
    // SAFETY: the caller transfers ownership of the pointee into the error variant.
    unsafe {
        TrySendError<T> error = TrySendError<T>.Full(move *source);
        return Err(move error);
    }
}

/// # Safety
/// `source` must point to a live `T` owned by the caller.
internal unsafe Result<Void, TrySendError<T>> __channel_try_full<T>(T* source)
    where T: copyable(T) {
    // SAFETY: copy the pointee into the error variant; the source remains owned by the caller.
    unsafe {
        TrySendError<T> error = TrySendError<T>.Full(*source);
        return Err(error);
    }
}

/// # Safety
/// `slot` must point to a constructed queue slot owned by the channel.
internal unsafe Result<T, ReceiveError> __channel_receive_ok<T>(T* slot)
    where T: movable(T) {
    // SAFETY: move the queued value out, then destroy the moved-from slot.
    unsafe {
        T value = move *slot;
        destroy_at<T>(slot);
        return Ok(move value);
    }
}

/// # Safety
/// `slot` must point to a constructed queue slot owned by the channel.
internal unsafe Result<T, ReceiveError> __channel_receive_ok<T>(T* slot)
    where T: copyable(T) {
    // SAFETY: copy the queued value out, then destroy the stored slot.
    unsafe {
        T value = *slot;
        destroy_at<T>(slot);
        return Ok(value);
    }
}

/// # Safety
/// `slot` must point to a constructed queue slot owned by the channel.
internal unsafe Result<T, TryReceiveError> __channel_try_receive_ok<T>(T* slot)
    where T: movable(T) {
    // SAFETY: move the queued value out, then destroy the moved-from slot.
    unsafe {
        T value = move *slot;
        destroy_at<T>(slot);
        return Ok(move value);
    }
}

/// # Safety
/// `slot` must point to a constructed queue slot owned by the channel.
internal unsafe Result<T, TryReceiveError> __channel_try_receive_ok<T>(T* slot)
    where T: copyable(T) {
    // SAFETY: copy the queued value out, then destroy the stored slot.
    unsafe {
        T value = *slot;
        destroy_at<T>(slot);
        return Ok(value);
    }
}

public shared class Channel<T> where T: sendable(T) & (is_value(T) | is_reference(T)) {
private:
    Mutex<ChannelState<T>> __state;
    Condvar __can_send;
    Condvar __can_receive;

public:
    public Channel(isize capacity) {
        if capacity < 1 { throw InvalidOperationException(); }
        T* storage = null;
        // SAFETY: allocate raw ring storage for capacity uninitialized slots.
        unsafe { storage = alloc_object_array<T>(capacity); }
        if storage == null { throw OutOfMemoryException(); }
        ChannelState<T> initial = ChannelState<T>(storage, capacity);
        __state = Mutex<ChannelState<T>>(move initial);
        __can_send = Condvar();
        __can_receive = Condvar();
    }

    public Result<Void, SendError<T>> send(T value) const {
        MutexGuard<ChannelState<T>> guard = __state.lock();
        while true {
            {
                ref ChannelState<T> state = guard.value();
                if state.closed {
                    // SAFETY: value is a live local owned by this call.
                    unsafe { return __channel_send_closed<T>(&value); }
                }
                if state.length < state.capacity {
                    isize tail = state.head + state.length;
                    if tail >= state.capacity { tail -= state.capacity; }
                    // SAFETY: slot points into the channel's ring storage at an empty index; value is a live local.
                    unsafe { __channel_store<T>(state.buffer + tail, &value); }
                    state.length += 1;
                    __can_receive.notify_one();
                    return Ok(Void());
                }
            }
            guard = __can_send.wait<ChannelState<T>>(guard);
        }
        // SAFETY: unreachable after an unconditional loop.
        unsafe { throw InvalidOperationException(); }
    }

    public Result<Void, TrySendError<T>> try_send(T value) const {
        MutexGuard<ChannelState<T>> guard = __state.lock();
        ref ChannelState<T> state = guard.value();
        if state.closed {
            // SAFETY: value is a live local owned by this call.
            unsafe { return __channel_try_closed<T>(&value); }
        }
        if state.length >= state.capacity {
            // SAFETY: value is a live local owned by this call.
            unsafe { return __channel_try_full<T>(&value); }
        }
        isize tail = state.head + state.length;
        if tail >= state.capacity { tail -= state.capacity; }
        // SAFETY: slot points into the channel's ring storage at an empty index; value is a live local.
        unsafe { __channel_store<T>(state.buffer + tail, &value); }
        state.length += 1;
        __can_receive.notify_one();
        return Ok(Void());
    }

    public Result<T, ReceiveError> receive() const {
        MutexGuard<ChannelState<T>> guard = __state.lock();
        while true {
            {
                ref ChannelState<T> state = guard.value();
                if state.length > 0 {
                    // SAFETY: the ring holds a constructed value at head; take and update the ring state.
                    unsafe {
                        isize head = state.head;
                        Result<T, ReceiveError> result =
                            __channel_receive_ok<T>(state.buffer + head);
                        isize next = head + 1;
                        if next >= state.capacity { next = 0; }
                        state.head = next;
                        state.length -= 1;
                        __can_send.notify_one();
                        return result;
                    }
                }
                if state.closed {
                    return Err(ReceiveError());
                }
            }
            guard = __can_receive.wait<ChannelState<T>>(guard);
        }
        // SAFETY: unreachable after an unconditional loop.
        unsafe { throw InvalidOperationException(); }
    }

    public Result<T, TryReceiveError> try_receive() const {
        MutexGuard<ChannelState<T>> guard = __state.lock();
        ref ChannelState<T> state = guard.value();
        if state.length > 0 {
            // SAFETY: the ring holds a constructed value at head; take and update the ring state.
            unsafe {
                isize head = state.head;
                Result<T, TryReceiveError> result =
                    __channel_try_receive_ok<T>(state.buffer + head);
                isize next = head + 1;
                if next >= state.capacity { next = 0; }
                state.head = next;
                state.length -= 1;
                __can_send.notify_one();
                return result;
            }
        }
        if state.closed {
            return Err(TryReceiveError.Closed);
        }
        return Err(TryReceiveError.Empty);
    }

    public void close() const {
        MutexGuard<ChannelState<T>> guard = __state.lock();
        ref ChannelState<T> state = guard.value();
        if state.closed { return; }
        state.closed = true;
        __can_send.notify_all();
        __can_receive.notify_all();
    }

    public bool is_closed() const {
        MutexGuard<ChannelState<T>> guard = __state.lock();
        ref ChannelState<T> state = guard.value();
        return state.closed;
    }

    public isize capacity() const {
        MutexGuard<ChannelState<T>> guard = __state.lock();
        ref ChannelState<T> state = guard.value();
        return state.capacity;
    }

    public isize length() const {
        MutexGuard<ChannelState<T>> guard = __state.lock();
        ref ChannelState<T> state = guard.value();
        return state.length;
    }

    public bool is_empty() const {
        MutexGuard<ChannelState<T>> guard = __state.lock();
        ref ChannelState<T> state = guard.value();
        return state.length == 0;
    }

    public ~Channel() {
        MutexGuard<ChannelState<T>> guard = __state.lock();
        ref ChannelState<T> state = guard.value();
        // SAFETY: destructor runs with no other channel owners; destroy queued values and release the ring storage.
        unsafe {
            T* buffer = state.buffer;
            isize capacity = state.capacity;
            isize index = state.head;
            isize remaining = state.length;
            while remaining > 0 {
                destroy_at<T>(buffer + index);
                index += 1;
                if index >= capacity { index = 0; }
                remaining -= 1;
            }
            state.length = 0;
            state.buffer = null;
            state.head = 0;
            free_object_array<T>(buffer, capacity);
        }
    }
}
