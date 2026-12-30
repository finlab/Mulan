unit issue621_channel_error_lifecycle;

use cstd.stdio;
use std.channel;

unsafe int next_serial = 1;
unsafe int live = 0;
unsafe int double_dtor = 0;
unsafe int[8192] used = [0];

int take_serial() {
    // SAFETY: counter.
    unsafe { int s = next_serial; next_serial += 1; return s; }
}

struct L {
    int serial;
    L() { serial = 0; }
    L(int v) { serial = take_serial(); // SAFETY: counter.
        unsafe { live += 1; } }
    L(const ref L o) { if o.serial != 0 { serial = take_serial(); // SAFETY: counter.
                unsafe { live += 1; } } else { serial = 0; } }
    L(move L o) { serial = o.serial; o.serial = 0; }
    void operator=(const ref L o) { release(); if o.serial != 0 { serial = take_serial(); // SAFETY: counter.
            unsafe { live += 1; } } else { serial = 0; } }
    void operator=(move L o) { release(); serial = o.serial; o.serial = 0; }
    void release() { if serial != 0 { // SAFETY: counter.
            unsafe { if serial > 0 and serial < 8192 { if used[serial] != 0 { double_dtor += 1; } used[serial] = 1; } live -= 1; } serial = 0; } }
    ~L() { release(); }
}

variant V { A L; B; }
variant W { X V; Y; }

void rep(int tag) {
    // SAFETY: stdout only.
    unsafe { printf(c"[%d] live=%d dd=%d next=%d\n", tag, live, double_dtor, next_serial); fflush(null); }
}

Option<L> make_opt(int k) { return Some(L(k)); }

int main() {
    // 1. send/receive lifecycle.
    {
        Channel<L> ch = new Channel<L>(2);
        ch.send(L(1));
        ch.send(move_val(L(2)));
        Result<L, ReceiveError> r1 = ch.receive();
        Result<L, ReceiveError> r2 = ch.receive();
        rep(10);
    }
    rep(11);
    // 2. closed send returns value.
    {
        Channel<L> ch = new Channel<L>(1);
        ch.close();
        Result<Void, SendError<L>> r = ch.send(L(3));
        match r { Err(e): { rep(20); } Ok(_): { } }
    }
    rep(21);
    // 3. full try_send returns value.
    {
        Channel<L> ch = new Channel<L>(1);
        ch.try_send(L(4));
        Result<Void, TrySendError<L>> r = ch.try_send(L(5));
        match r { Err(e): { rep(30); } Ok(_): { } }
        Result<L, TryReceiveError> pr = ch.try_receive();
        match pr { Ok(v): { rep(31); } Err(e): { rep(31); } }
    }
    rep(32);
    // 4. drop channel with queued values.
    {
        Channel<L> ch = new Channel<L>(2);
        ch.try_send(L(6));
        ch.try_send(L(7));
        rep(40);
    }
    rep(41);
    // SAFETY: stdout only.
    unsafe { fflush(null); }
    return 0;
}

L move_val(L v) { return move v; }

