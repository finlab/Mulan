unit std_channel_core;

use std.channel;
use std.fiber;
use std.atomic;
use std.rc;

unsafe int live_items;

void item_up() {
    // SAFETY: test-driver counter.
    unsafe { live_items += 1; }
}

int item_count() {
    // SAFETY: test-driver counter.
    unsafe { return live_items; }
}

struct Item {
    public int value;
    public Item(int v) {
        value = v;
        item_up();
    }
    public Item(const ref Item other) {
        value = other.value;
        item_up();
    }
    public Item(move Item other) {
        value = other.value;
        other.value = -1;
        item_up();
    }
    public void operator=(const ref Item other) { value = other.value; }
    public void operator=(move Item other) { value = other.value; other.value = -1; }
    public ~Item() {
        // SAFETY: test-driver counter.
        unsafe { live_items -= 1; }
    }
}

int main() {
    // try_send / try_receive / close values and FIFO wrap.
    {
        Channel<int> ch = new Channel<int>(3);
        if ch.capacity() != 3 or not ch.is_empty() or ch.length() != 0 { return 1; }
        if ch.is_closed() { return 2; }
        if ch.try_send(1).is_err() or ch.try_send(2).is_err() { return 3; }
        if ch.receive().unwrap_or(0) != 1 { return 4; }
        if ch.send(3).is_err() or ch.send(4).is_err() { return 5; }
        if ch.receive().unwrap_or(0) != 2 { return 6; }
        if ch.receive().unwrap_or(0) != 3 { return 7; }
        if ch.receive().unwrap_or(0) != 4 { return 8; }
        if ch.try_receive().is_ok() { return 9; }

        // Full / Empty / Closed errors carry their payloads.
        if ch.try_send(10).is_err() { return 10; }
        if ch.try_send(20).is_err() { return 11; }
        if ch.try_send(25).is_err() { return 44; }
        if ch.try_send(30).is_ok() { return 12; }
        Result<Void, TrySendError<int>> full = ch.try_send(30);
        match move full {
            Err(e): {
                match move e {
                    TrySendError<int>.Full(v): { if v != 30 { return 13; } }
                    TrySendError<int>.Closed(_): { return 14; }
                }
            }
            Ok(_): { return 15; }
        }
        ch.close();
        ch.close();
        if not ch.is_closed() { return 16; }
        Result<Void, SendError<int>> closed = ch.send(40);
        match move closed {
            Err(e): { if e.value != 40 { return 17; } }
            Ok(_): { return 18; }
        }
        if ch.receive().unwrap_or(0) != 10 { return 19; }
        if ch.receive().unwrap_or(0) != 20 { return 20; }
        if ch.receive().unwrap_or(0) != 25 { return 45; }
        if ch.receive().is_ok() { return 21; }
        Result<Void, TrySendError<int>> closed_try = ch.try_send(50);
        match move closed_try {
            Err(e): {
                match move e {
                    TrySendError<int>.Closed(v): { if v != 50 { return 22; } }
                    TrySendError<int>.Full(_): { return 23; }
                }
            }
            Ok(_): { return 24; }
        }
        Result<int, TryReceiveError> empty_closed = ch.try_receive();
        match empty_closed {
            Err(e): { if e != TryReceiveError.Closed { return 25; } }
            Ok(_): { return 26; }
        }
    }

    // Invalid capacity raises InvalidOperationException.
    {
        bool caught = false;
        try {
            Channel<int> bad = new Channel<int>(0);
        } catch (InvalidOperationException e) {
            caught = true;
        }
        if not caught { return 27; }
    }

    // Queued values are destroyed when the last handle drops.
    {
        Channel<Item> ch = new Channel<Item>(2);
        if ch.send(Item(1)).is_err() or ch.send(Item(2)).is_err() { return 28; }
        if item_count() != 2 { return 29; }
    }
    if item_count() != 0 { return 30; }

    // Main root task blocks on receive; a spawned task supplies the value.
    {
        Channel<int> ch = new Channel<int>(1);
        FiberGroup group = new FiberGroup();
        group.spawn(lambda [ch] () => {
            if ch.send(123).is_err() { throw InvalidOperationException(); }
        });
        Result<int, ReceiveError> got = ch.receive();
        if got.is_err() { return 31; }
        if (move got).unwrap() != 123 { return 32; }
        if group.join().is_err() { return 33; }
    }

    // Bounded MPMC pipeline: 2 producers, 2 consumers.
    {
        Channel<int> ch = new Channel<int>(2);
        Arc<Atomic<int>> sum0 = Arc<Atomic<int>>(Atomic<int>(0));
        Arc<Atomic<int>> sum1 = Arc<Atomic<int>>(Atomic<int>(0));
        FiberGroup group = new FiberGroup();
        group.spawn(lambda [ch] () => {
            int i = 0;
            while i < 50 {
                if ch.send(i).is_err() { throw InvalidOperationException(); }
                i += 1;
            }
        });
        group.spawn(lambda [ch] () => {
            int i = 50;
            while i < 100 {
                if ch.send(i).is_err() { throw InvalidOperationException(); }
                i += 1;
            }
        });
        group.spawn(lambda [ch, sum0] () => {
            int i = 0;
            while i < 50 {
                Result<int, ReceiveError> r = ch.receive();
                if r.is_err() { throw InvalidOperationException(); }
                sum0.value().fetch_add((move r).unwrap(), MemoryOrder.Relaxed);
                i += 1;
            }
        });
        group.spawn(lambda [ch, sum1] () => {
            int i = 0;
            while i < 50 {
                Result<int, ReceiveError> r = ch.receive();
                if r.is_err() { throw InvalidOperationException(); }
                sum1.value().fetch_add((move r).unwrap(), MemoryOrder.Relaxed);
                i += 1;
            }
        });
        if group.join().is_err() { return 34; }
        if sum0.value().load(MemoryOrder.Acquire) + sum1.value().load(MemoryOrder.Acquire) != 4950 {
            return 35;
        }
        if ch.length() != 0 or not ch.is_empty() { return 36; }
    }

    // Closing wakes a blocked sender and returns its value.
    {
        Channel<int> ch = new Channel<int>(1);
        if ch.try_send(1).is_err() { return 37; }
        Arc<Atomic<int>> send_result = Arc<Atomic<int>>(Atomic<int>(0));
        FiberGroup group = new FiberGroup();
        group.spawn(lambda [ch, send_result] () => {
            Result<Void, SendError<int>> r = ch.send(77);
            match move r {
                Err(e): { send_result.value().store(e.value, MemoryOrder.Relaxed); }
                Ok(_): { send_result.value().store(-1, MemoryOrder.Relaxed); }
            }
        });
        int spin = 0;
        while spin < 1000 { yield(); spin += 1; }
        ch.close();
        if group.join().is_err() { return 38; }
        if send_result.value().load(MemoryOrder.Acquire) != 77 { return 39; }
        Result<int, ReceiveError> got = ch.receive();
        if got.is_err() or (move got).unwrap() != 1 { return 40; }
        if ch.receive().is_ok() { return 41; }
    }

    // Closing wakes a blocked receiver.
    {
        Channel<int> ch = new Channel<int>(1);
        Arc<Atomic<int>> state = Arc<Atomic<int>>(Atomic<int>(0));
        FiberGroup group = new FiberGroup();
        group.spawn(lambda [ch, state] () => {
            if ch.receive().is_err() { state.value().store(1, MemoryOrder.Relaxed); }
        });
        int spin = 0;
        while spin < 1000 { yield(); spin += 1; }
        ch.close();
        if group.join().is_err() { return 42; }
        if state.value().load(MemoryOrder.Acquire) != 1 { return 43; }
    }

    return 0;
}
