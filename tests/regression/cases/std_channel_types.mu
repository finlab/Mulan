unit std_channel_types;

use std.channel;

nomove struct CopyOnly {
    public int value;
    public CopyOnly(int v) { value = v; }
}

nocopy struct MoveOnly {
    public int value;
    public MoveOnly(int v) { value = v; }
    public MoveOnly(move MoveOnly other) { value = other.value; other.value = -1; }
    public void operator=(move MoveOnly other) { value = other.value; other.value = -1; }
    public ~MoveOnly() { }
}

unsafe int throw_on_copy_at;
unsafe int copy_count;

bool should_throw_copy() {
    // SAFETY: test hook counters.
    unsafe {
        copy_count += 1;
        return throw_on_copy_at > 0 and copy_count == throw_on_copy_at;
    }
}

nomove struct Bomb {
    public int value;
    public Bomb(int v) { value = v; }
    public Bomb(const ref Bomb other) {
        if should_throw_copy() { throw InvalidOperationException(); }
        value = other.value;
    }
    public void operator=(const ref Bomb other) { value = other.value; }
    public ~Bomb() { }
}

int main() {
    // Copy-only payload.
    {
        Channel<CopyOnly> ch = new Channel<CopyOnly>(1);
        CopyOnly a = CopyOnly(5);
        if ch.try_send(a).is_err() { return 1; }
        Result<CopyOnly, TryReceiveError> got = ch.try_receive();
        if got.is_err() { return 2; }
        CopyOnly b = CopyOnly(0);
        match got {
            Ok(item): { b = item; }
            Err(_): { return 3; }
        }
        if b.value != 5 or a.value != 5 { return 4; }
        ch.close();
        Result<Void, SendError<CopyOnly>> closed = ch.send(a);
        match closed {
            Err(e): { if e.value.value != 5 { return 5; } }
            Ok(_): { return 6; }
        }
    }

    // Move-only payload.
    {
        Channel<MoveOnly> ch = new Channel<MoveOnly>(1);
        MoveOnly a = MoveOnly(9);
        if ch.try_send(move a).is_err() { return 7; }
        Result<MoveOnly, TryReceiveError> got = ch.try_receive();
        if got.is_err() { return 8; }
        MoveOnly b = (move got).unwrap();
        if b.value != 9 { return 9; }
        ch.close();
        MoveOnly c = MoveOnly(11);
        Result<Void, SendError<MoveOnly>> closed = ch.send(move c);
        match move closed {
            Err(e): { if e.value.value != 11 { return 10; } }
            Ok(_): { return 11; }
        }
    }

    // String payload preserves FIFO order.
    {
        Channel<String> ch = new Channel<String>(2);
        if ch.send("alpha").is_err() or ch.send("beta").is_err() { return 12; }
        Result<String, ReceiveError> a = ch.receive();
        Result<String, ReceiveError> b = ch.receive();
        if a.is_err() or b.is_err() { return 13; }
        if (move a).unwrap() != "alpha" or (move b).unwrap() != "beta" { return 14; }
    }

    // Zero-sized payload.
    {
        Channel<Void> ch = new Channel<Void>(2);
        if ch.try_send(Void()).is_err() or ch.try_send(Void()).is_err() { return 15; }
        if ch.try_receive().is_err() or ch.try_receive().is_err() { return 16; }
        if not ch.is_empty() { return 17; }
    }

    // Throwing copy hook on enqueue leaves the channel valid and empty.
    {
        Channel<Bomb> ch = new Channel<Bomb>(1);
        Bomb a = Bomb(42);
        // First copy builds send's parameter, second copy is the enqueue.
        // SAFETY: test hook configuration.
        unsafe { throw_on_copy_at = 2; copy_count = 0; }
        bool caught = false;
        try {
            Result<Void, SendError<Bomb>> r = ch.send(a);
        } catch (InvalidOperationException e) {
            caught = true;
        }
        // SAFETY: reset test hook.
        unsafe { throw_on_copy_at = 0; }
        if not caught or ch.length() != 0 { return 18; }
        if ch.try_send(a).is_err() or ch.length() != 1 { return 19; }

        // Throwing copy hook on dequeue does not remove the queued value.
        // SAFETY: test hook configuration.
        unsafe { throw_on_copy_at = 1; copy_count = 0; }
        caught = false;
        try {
            Result<Bomb, TryReceiveError> r = ch.try_receive();
        } catch (InvalidOperationException e) {
            caught = true;
        }
        // SAFETY: reset test hook.
        unsafe { throw_on_copy_at = 0; }
        if not caught or ch.length() != 1 { return 20; }
        Result<Bomb, TryReceiveError> got = ch.try_receive();
        if got.is_err() { return 21; }
        Bomb b = Bomb(0);
        match got {
            Ok(item): { b = item; }
            Err(_): { return 22; }
        }
        if b.value != 42 or ch.length() != 0 { return 23; }
    }

    return 0;
}
