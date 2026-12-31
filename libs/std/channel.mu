// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.mem;
use std.sync;
use std.time;
use std.atomic;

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

internal struct __WaitWord {
    void* address;
    uint expected;
}

extern int muc_rt_wait_many(void* words, isize count, long timeout_ns, uint* cancel_word, isize* out_index);

public shared class Channel<T> where T: sendable(T) {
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

    public Result<T, TryReceiveError> receive_timeout(Duration timeout) const {
        const long timeout_ns = timeout.as_nanoseconds();
        const SteadyTime start = SteadyTime.now();
        MutexGuard<ChannelState<T>> guard = __state.lock();
        while true {
            {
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
                if state.closed { return Err(TryReceiveError.Closed); }
            }
            const long elapsed = start.elapsed().as_nanoseconds();
            const long left = if timeout_ns <= elapsed { 0 } else { timeout_ns - elapsed };
            if left <= 0 { return Err(TryReceiveError.Empty); }
            const bool signaled = __can_receive.wait_timeout<ChannelState<T>>(
                guard, Duration.from_nanoseconds(left));
            if not signaled { return Err(TryReceiveError.Empty); }
        }
        // SAFETY: unreachable after the unconditional loop.
        unsafe { throw InvalidOperationException(); }
    }

    public void close() const {
        MutexGuard<ChannelState<T>> guard = __state.lock();
        ref ChannelState<T> state = guard.value();
        if state.closed { return; }
        state.closed = true;
        __can_send.notify_all();
        __can_receive.notify_all();
    }

    // Internal bridge for select/select_timeout: the sequence word bumped whenever a send
    // or close makes a receive possible.
    public uint* __receive_word() const {
        return __can_receive.__wake_address();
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

// ---- select / select_timeout (stage B4) ----
// Multiplexes a receive over several channels: waits until at least one channel can
// complete a receive (a queued message or closed-and-drained) and reports the lowest
// ready index. Each channel's wait word is its receiver wake sequence, bumped on every
// send and on close, so wait_many parks until a channel becomes ready without a race:
// the word snapshot is taken before probing the queue and re-checked by wait_many.

// Payload of `SelectOutcome.Received`: the ready channel's index and its received value.
public struct Selected<T> {
    public isize index;
    public T value;
}

public variant SelectOutcome<T> {
    Received Selected<T>;
    Closed isize;
    TimedOut;
}

private SelectOutcome<T> __select<T>(Channel<T>[] channels, long timeout_ns)
    where T: sendable(T) {
    const isize count = channels.length();
    if count <= 0 { throw InvalidOperationException(); }
    const SteadyTime start = SteadyTime.now();
    __WaitWord* words = null;
    // SAFETY: alloc_object_array returns `count` raw value slots for __WaitWord.
    unsafe { words = alloc_object_array<__WaitWord>(count); }
    if words == null { throw OutOfMemoryException(); }
    bool words_freed = false;
    try {
        while true {
            isize i = 0;
            while i < count {
                uint* word = channels[i].__receive_word();
                uint observed = 0u;
                // SAFETY: word points at the channel's live, 4-byte aligned wake sequence word.
                unsafe { observed = atomic_load<uint>(word, MemoryOrder.Acquire); }
                // SAFETY: words[i] is within the `count` allocated slots.
                unsafe {
                    words[i].address = word as void*;
                    words[i].expected = observed;
                }
                i += 1;
            }
            i = 0;
            while i < count {
                Result<T, TryReceiveError> r = channels[i].try_receive();
                if r.is_ok() {
                    Selected<T> selected = { i, (move r).unwrap() };
                    words_freed = true;
                    // SAFETY: release the word array allocated above.
                    unsafe { free_object_array<__WaitWord>(words, count); }
                    return SelectOutcome<T>.Received(move selected);
                }
                TryReceiveError error = (move r).unwrap_error();
                if error == TryReceiveError.Closed {
                    words_freed = true;
                    // SAFETY: release the word array allocated above.
                    unsafe { free_object_array<__WaitWord>(words, count); }
                    return SelectOutcome<T>.Closed(i);
                }
                i += 1;
            }
            long left = timeout_ns;
            if timeout_ns >= 0 {
                left = timeout_ns - start.elapsed().as_nanoseconds();
                if left <= 0 {
                    words_freed = true;
                    // SAFETY: release the word array allocated above.
                    unsafe { free_object_array<__WaitWord>(words, count); }
                    return SelectOutcome<T>.TimedOut;
                }
            }
            isize index = 0;
            int status = 0;
            // SAFETY: words holds `count` live wait words addressing the channels' wake words.
            unsafe { status = muc_rt_wait_many(words as void*, count, left, null, &index); }
            if status == 1 {
                words_freed = true;
                // SAFETY: release the word array allocated above.
                unsafe { free_object_array<__WaitWord>(words, count); }
                return SelectOutcome<T>.TimedOut;
            }
            if status != 0 {
                words_freed = true;
                // SAFETY: release the word array allocated above.
                unsafe { free_object_array<__WaitWord>(words, count); }
                throw InvalidOperationException();
            }
        }
    } catch (Exception e) {
        if not words_freed {
            // SAFETY: release the word array allocated above on the exceptional path.
            unsafe { free_object_array<__WaitWord>(words, count); }
        }
        throw;
    }
    // SAFETY: unreachable after the unconditional loop.
    unsafe { throw InvalidOperationException(); }
}

// Waits until any channel in `channels` has a message or is closed; returns the lowest
// ready index. Cancellation of the waiting task throws InvalidOperationException.
public SelectOutcome<T> select<T>(Channel<T>[] channels)
    where T: sendable(T) {
    return __select<T>(channels, -1L);
}

// Like `select`, but returns TimedOut when no channel becomes ready within `timeout`.
public SelectOutcome<T> select_timeout<T>(Channel<T>[] channels, Duration timeout)
    where T: sendable(T) {
    long timeout_ns = timeout.as_nanoseconds();
    if timeout_ns < 0 { timeout_ns = 0; }
    return __select<T>(channels, timeout_ns);
}
