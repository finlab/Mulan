// std_queue_core — Queue<T> FIFO task API, cursor order, guards, and wraparound.
unit std_queue_core;

use cstd.stdio;
use std.queue;
use std.cursors;
use std.algorithm;

int const_sum(const ref Queue<int> q) {
    int total = 0;
    for const ref x in q.items() {
        total += x;
    }
    return total;
}

int const_front(const ref Queue<int> q) {
    return q.peek().unwrap();
}

int bump_refs(Queue<int> q) {
    int total = 0;
    for ref x in q.items_mut() {
        x += 1;
        total += x;
    }
    return total;
}

// Returns a cursor after its Queue handle is gone: the cursor keeps the state alive.
QueueItemsCursor<int> orphan_cursor() {
    Queue<int> q = [7, 8, 9];
    auto it = q.items();
    return move it;
}

int main() {
    Queue<int> empty = new Queue<int>();
    if not empty.is_empty() or empty.length() != 0 { return 1; }
    if empty.pop().is_some() or empty.peek().is_some() { return 2; }
    Queue<int> empty_list = [];
    if not empty_list.is_empty() or empty_list.length() != 0 { return 3; }

    // push/pop/peek are FIFO: back in, front out.
    Queue<int> q = Queue<int>.with_capacity(4);
    if q.capacity() != 4 or q.length() != 0 { return 4; }
    q.push(1);
    q.push(2);
    q.push(3);
    if q.length() != 3 or q.peek().unwrap() != 1 { return 5; }
    if q.pop().unwrap() != 1 or q.peek().unwrap() != 2 { return 6; }
    q.push(4);
    if q.pop().unwrap() != 2 or q.pop().unwrap() != 3 or q.pop().unwrap() != 4 { return 7; }
    if q.pop().is_some() or q.peek().is_some() { return 8; }

    // Elements conversion keeps iteration order: the first element is the front.
    Queue<int> q2 = [4, 5, 6];
    if q2.length() != 3 or q2.peek().unwrap() != 4 { return 9; }
    if const_sum(q2) != 15 or const_front(q2) != 4 { return 10; }
    int[] arr = q2.items().to_array();
    if arr.length() != 3 or arr[0] != 4 or arr[2] != 6 { return 11; }

    // Handle assignment shares storage; clone is independent.
    Queue<int> same = q2;
    same.push(7);
    int[] grown = q2.items().to_array();
    if grown.length() != 4 or grown[3] != 7 { return 12; }
    Queue<int> copy = q2.clone();
    copy.pop();
    if q2.length() != 4 or copy.length() != 3 { return 13; }
    if q2.peek().unwrap() != 4 or copy.peek().unwrap() != 5 { return 14; }

    // items_mut writes elements in place through the FIFO cursor.
    if bump_refs(copy) != 21 { return 15; }
    int[] bumped = copy.items().to_array();
    if bumped[0] != 6 or bumped[2] != 8 { return 16; }

    // Active read cursors block structural edits; reads and length still work.
    {
        auto it = q2.items();
        int blocked = 0;
        try { q2.push(9); } catch (BorrowConflictException e) { blocked += 1; }
        try { auto p = q2.pop(); } catch (BorrowConflictException e) { blocked += 1; }
        try { q2.clear(); } catch (BorrowConflictException e) { blocked += 1; }
        if blocked != 3 { return 17; }
        if q2.peek().unwrap() != 4 or q2.length() != 4 { return 18; }
    }
    q2.push(8);
    if q2.length() != 5 { return 19; }

    // Cursor copies keep the guard count; after both die edits succeed again.
    {
        auto it2 = q2.items();
        {
            auto it3 = it2;
            int blocked = 0;
            try { q2.push(9); } catch (BorrowConflictException e) { blocked += 1; }
            if blocked != 1 { return 20; }
        }
        int still = 0;
        try { q2.push(9); } catch (BorrowConflictException e) { still += 1; }
        if still != 1 { return 21; }
    }
    q2.push(9);
    if q2.length() != 6 { return 22; }

    // The mutable cursor is exclusive against other cursors and structural edits.
    {
        auto mut_it = q2.items_mut();
        int blocked = 0;
        try { auto r = q2.items(); } catch (BorrowConflictException e) { blocked += 1; }
        try { q2.push(10); } catch (BorrowConflictException e) { blocked += 1; }
        if blocked != 2 { return 23; }
    }

    // Cursor position checks: current() before next() and after exhaustion.
    {
        auto it4 = q2.items();
        int bad = 0;
        try { int v = it4.current(); } catch (IndexException e) { bad += 1; }
        if bad != 1 { return 24; }
        int n = 0;
        while it4.next() { n += 1; }
        if n != 6 or it4.next() { return 25; }
    }

    // Cursor copy assignment and acquire_* guard entries keep counts balanced.
    {
        Queue<int> gs = [1, 2, 3];
        {
            auto it_a = gs.items();
            {
                auto it_b = gs.items();
                it_b = it_a;
                int blocked = 0;
                try { gs.push(4); } catch (BorrowConflictException e) { blocked += 1; }
                if blocked != 1 { return 26; }
            }
            int still = 0;
            try { gs.push(4); } catch (BorrowConflictException e) { still += 1; }
            if still != 1 { return 27; }
        }
        {
            QueueBorrowGuard<int> g = gs.acquire_read();
            int blocked = 0;
            try { gs.pop(); } catch (BorrowConflictException e) { blocked += 1; }
            if blocked != 1 { return 28; }
        }
        {
            QueueBorrowGuard<int> w = gs.acquire_write();
            int blocked = 0;
            try { auto r = gs.items(); } catch (BorrowConflictException e) { blocked += 1; }
            try { gs.clear(); } catch (BorrowConflictException e) { blocked += 1; }
            if blocked != 2 { return 29; }
        }
        gs.push(4);
        if gs.length() != 4 { return 30; }
    }

    // A cursor keeps the shared storage alive after the Queue handle is gone.
    {
        QueueItemsCursor<int> orphan = orphan_cursor();
        int seq = 0;
        while orphan.next() {
            seq = seq * 10 + orphan.current();
        }
        if seq != 789 or orphan.next() { return 31; }
    }

    // Moving a cursor transfers its guard; the moved-from cursor releases nothing.
    {
        Queue<int> ms = [1, 2, 3];
        {
            auto it_a = ms.items();
            auto it_b = move it_a;
            int blocked = 0;
            try { ms.push(4); } catch (BorrowConflictException e) { blocked += 1; }
            if blocked != 1 { return 32; }
            int n = 0;
            while it_b.next() { n += 1; }
            if n != 3 { return 33; }
        }
        ms.push(4);
        if ms.length() != 4 { return 34; }
    }

    // clear destroys elements and keeps capacity.
    const isize qcap = q2.capacity();
    q2.clear();
    if q2.length() != 0 or q2.capacity() != qcap { return 35; }
    q2.push(1);
    if q2.pop().unwrap() != 1 { return 36; }

    // Negative capacity is rejected.
    int rejected = 0;
    try { auto bad_queue = Queue<int>.with_capacity(-1); } catch (InvalidOperationException e) {
        rejected = 1;
    }
    if rejected != 1 { return 37; }

    // Terminal algorithms consume the FIFO cursor chain.
    Queue<int> chain = [1, 2, 3, 4];
    int total = chain.items().fold(0, lambda (int acc, const ref int x) => acc * 10 + x);
    if total != 1234 { return 38; }

    // Ring wraparound: head moves past the block end and growth unwraps in FIFO order.
    {
        Queue<int> w = new Queue<int>();
        for i in 0..4 { w.push(i); }
        if w.capacity() != 4 or w.length() != 4 { return 39; }
        if w.pop().unwrap() != 0 { return 40; }
        w.push(4);                       // wraps to the slot freed by pop
        if w.pop().unwrap() != 1 { return 41; }
        w.push(5);
        w.push(6);                       // full: grows to 8, order 2, 3, 4, 5, 6
        if w.length() != 5 or w.capacity() != 8 { return 42; }
        int[] ww = w.items().to_array();
        if ww.length() != 5 or ww[0] != 2 or ww[4] != 6 { return 43; }
        if w.peek().unwrap() != 2 { return 44; }
        int seq = 0;
        for const ref x in w.items() {
            seq = seq * 10 + x;
        }
        if seq != 23456 { return 45; }
        for i in 0..5 {
            if w.pop().unwrap() != 2 + i { return 46; }
        }
        if w.length() != 0 or w.pop().is_some() { return 47; }
        w.push(11);
        if w.length() != 1 or w.peek().unwrap() != 11 or w.pop().unwrap() != 11 { return 48; }
    }

    // SAFETY: the regression driver writes to stdout through C stdio.
    unsafe { puts(c"std queue core ok"); }
    return 0;
}
