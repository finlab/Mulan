// std_deque_core — Deque<T> ring API, logical order, wraparound, cursors, and guards.
unit std_deque_core;

use cstd.stdio;
use std.deque;
use std.cursors;
use std.algorithm;

int const_sum(const ref Deque<int> d) {
    int total = 0;
    for const ref x in d.items() {
        total += x;
    }
    return total;
}

int const_front(const ref Deque<int> d) {
    return d.first().unwrap();
}

int const_index(const ref Deque<int> d, isize index) {
    return d[index];
}

int for_in_sum(const ref Deque<int> d) {
    int total = 0;
    for x in d {
        total += x;
    }
    return total;
}

int bump_by_for_in(Deque<int> d) {
    int total = 0;
    for ref x in d {
        x += 1;
        total += x;
    }
    return total;
}

int bump_refs(Deque<int> d) {
    int total = 0;
    for ref x in d.items_mut() {
        x += 1;
        total += x;
    }
    return total;
}

// Returns a cursor after its Deque handle is gone: the cursor keeps the state alive.
DequeItemsCursor<int> orphan_cursor() {
    Deque<int> d = [7, 8, 9];
    auto it = d.items();
    return move it;
}

int main() {
    Deque<int> empty = new Deque<int>();
    if not empty.is_empty() or empty.length() != 0 { return 1; }
    if empty.pop_front().is_some() or empty.pop_back().is_some() { return 2; }
    if empty.first().is_some() or empty.last().is_some() { return 3; }
    Deque<int> empty_list = [];
    if not empty_list.is_empty() or empty_list.length() != 0 { return 4; }

    // push_front/pop_front/push_back/pop_back and logical indexing.
    Deque<int> d = Deque<int>.with_capacity(8);
    if d.capacity() != 8 or d.length() != 0 { return 5; }
    d.push_back(1);
    d.push_back(2);
    d.push_front(0);
    if d.length() != 3 { return 6; }
    if d.first().unwrap() != 0 or d.last().unwrap() != 2 { return 7; }
    if d[0] != 0 or d[1] != 1 or d[2] != 2 { return 8; }
    if d.pop_front().unwrap() != 0 or d.pop_back().unwrap() != 2 { return 9; }
    if d.pop_front().unwrap() != 1 or d.pop_front().is_some() { return 10; }
    if not d.is_empty() or d.pop_back().is_some() { return 11; }

    // Elements conversion keeps iteration order: the first element is the front.
    Deque<int> lit = [4, 5, 6];
    if lit.length() != 3 or lit.first().unwrap() != 4 or lit.last().unwrap() != 6 { return 12; }
    if const_sum(lit) != 15 or const_front(lit) != 4 or const_index(lit, 2) != 6 { return 13; }
    if for_in_sum(lit) != 15 { return 95; }
    int[] arr = lit.items().to_array();
    if arr.length() != 3 or arr[0] != 4 or arr[2] != 6 { return 14; }
    {
        Deque<int> for_in = [1, 2, 3];
        if bump_by_for_in(for_in) != 9 { return 96; }
        if for_in[0] != 2 or for_in[2] != 4 { return 97; }
        if for_in_sum(for_in) != 9 { return 98; }
    }

    // Handle assignment shares storage; clone is independent.
    Deque<int> same = lit;
    same.push_back(7);
    if lit.length() != 4 or lit.last().unwrap() != 7 { return 15; }
    Deque<int> copy = lit.clone();
    copy.pop_back();
    copy.push_front(0);
    if lit.length() != 4 or copy.length() != 4 { return 16; }
    if lit[0] != 4 or copy[0] != 0 or copy[3] != 6 { return 17; }

    // items_mut writes elements in place through the logical-order cursor.
    if bump_refs(copy) != 19 { return 18; }
    if copy[0] != 1 or copy[3] != 7 { return 19; }

    // Active read cursors block structural edits; reads and length still work.
    {
        auto it = lit.items();
        int blocked = 0;
        try { lit.push_back(9); } catch (BorrowConflictException e) { blocked += 1; }
        try { auto p = lit.pop_front(); } catch (BorrowConflictException e) { blocked += 1; }
        try { lit.push_front(8); } catch (BorrowConflictException e) { blocked += 1; }
        try { lit.clear(); } catch (BorrowConflictException e) { blocked += 1; }
        try { lit.insert_at(1, 5); } catch (BorrowConflictException e) { blocked += 1; }
        try { auto r = lit.remove_at(1); } catch (BorrowConflictException e) { blocked += 1; }
        if blocked != 6 { return 20; }
        if lit.first().unwrap() != 4 or lit.last().unwrap() != 7 or lit.length() != 4 { return 21; }
    }
    lit.push_back(8);
    if lit.length() != 5 or lit.last().unwrap() != 8 { return 22; }

    // Cursor copies keep the guard count; after both die edits succeed again.
    {
        auto it2 = lit.items();
        {
            auto it3 = it2;
            int blocked = 0;
            try { lit.push_back(9); } catch (BorrowConflictException e) { blocked += 1; }
            if blocked != 1 { return 23; }
        }
        int still = 0;
        try { lit.push_back(9); } catch (BorrowConflictException e) { still += 1; }
        if still != 1 { return 24; }
    }
    lit.push_back(9);
    if lit.length() != 6 { return 25; }

    // The mutable cursor is exclusive against other cursors and structural edits.
    {
        auto mut_it = lit.items_mut();
        int blocked = 0;
        try { auto r = lit.items(); } catch (BorrowConflictException e) { blocked += 1; }
        try { lit.push_front(10); } catch (BorrowConflictException e) { blocked += 1; }
        if blocked != 2 { return 26; }
    }

    // Cursor position checks: current() before next() and after exhaustion.
    {
        auto it4 = lit.items();
        int bad = 0;
        try { int v = it4.current(); } catch (IndexException e) { bad += 1; }
        if bad != 1 { return 27; }
        int n = 0;
        while it4.next() { n += 1; }
        if n != 6 or it4.next() { return 28; }
    }

    // Cursor copy assignment and acquire_* guard entries keep counts balanced.
    {
        Deque<int> gs = [1, 2, 3];
        {
            auto it_a = gs.items();
            {
                auto it_b = gs.items();
                it_b = it_a;
                int blocked = 0;
                try { gs.push_back(4); } catch (BorrowConflictException e) { blocked += 1; }
                if blocked != 1 { return 29; }
            }
            int still = 0;
            try { gs.push_back(4); } catch (BorrowConflictException e) { still += 1; }
            if still != 1 { return 30; }
        }
        {
            DequeBorrowGuard<int> g = gs.acquire_read();
            int blocked = 0;
            try { gs.pop_front(); } catch (BorrowConflictException e) { blocked += 1; }
            if blocked != 1 { return 31; }
        }
        {
            DequeBorrowGuard<int> w = gs.acquire_write();
            int blocked = 0;
            try { auto r = gs.items(); } catch (BorrowConflictException e) { blocked += 1; }
            try { gs.clear(); } catch (BorrowConflictException e) { blocked += 1; }
            if blocked != 2 { return 32; }
        }
        gs.push_back(4);
        if gs.length() != 4 { return 33; }
    }

    // A cursor keeps the shared storage alive after the Deque handle is gone.
    {
        DequeItemsCursor<int> orphan = orphan_cursor();
        int seq = 0;
        while orphan.next() {
            seq = seq * 10 + orphan.current();
        }
        if seq != 789 or orphan.next() { return 34; }
    }

    // Moving a cursor transfers its guard; the moved-from cursor releases nothing.
    {
        Deque<int> ms = [1, 2, 3];
        {
            auto it_a = ms.items();
            auto it_b = move it_a;
            int blocked = 0;
            try { ms.push_back(4); } catch (BorrowConflictException e) { blocked += 1; }
            if blocked != 1 { return 35; }
            int n = 0;
            while it_b.next() { n += 1; }
            if n != 3 { return 36; }
        }
        ms.push_back(4);
        if ms.length() != 4 { return 37; }
    }

    // clear destroys elements and keeps capacity.
    const isize lit_cap = lit.capacity();
    lit.clear();
    if lit.length() != 0 or lit.capacity() != lit_cap { return 38; }
    lit.push_front(1);
    lit.push_back(2);
    if lit.pop_front().unwrap() != 1 or lit.pop_back().unwrap() != 2 { return 39; }

    // Negative capacity is rejected.
    int rejected = 0;
    try { auto bad_deque = Deque<int>.with_capacity(-1); } catch (InvalidOperationException e) {
        rejected = 1;
    }
    if rejected != 1 { return 40; }

    // Terminal algorithms consume the logical-order cursor chain.
    Deque<int> chain = [1, 2, 3, 4];
    int total = chain.items().fold(0, lambda (int acc, const ref int x) => acc * 10 + x);
    if total != 1234 { return 41; }

    // Capacity controls, to_array, split_off, truncate, clear.
    Deque<int> capped = Deque<int>.with_capacity(8);
    if capped.capacity() != 8 or capped.length() != 0 { return 42; }
    if not capped.try_reserve(16) { return 43; }
    if capped.capacity() < 16 { return 44; }
    if capped.try_reserve(1000000000000000000) { return 45; }
    if capped.try_reserve(-1) { return 46; }
    capped.push_back(10);
    capped.push_back(20);
    capped.push_back(30);
    capped.shrink_to_fit();
    if capped.capacity() != 3 { return 47; }
    int[] capped_arr = capped.to_array();
    if capped_arr.length() != 3 or capped_arr[0] != 10 or capped_arr[2] != 30 { return 48; }
    Deque<int> tail = capped.split_off(1);
    if capped.length() != 1 or capped[0] != 10 { return 49; }
    if tail.length() != 2 or tail[0] != 20 or tail[1] != 30 { return 50; }
    tail.truncate(1);
    if tail.length() != 1 or tail[0] != 20 { return 51; }
    tail.truncate(9);
    if tail.length() != 1 { return 52; }
    tail.clear();
    if not tail.is_empty() { return 53; }
    capped.clear();
    if not capped.is_empty() { return 54; }

    // Queries.
    Deque<int> q = [4, 2, 3, 2, 7];
    if q.index_of(2).unwrap() != 1 or q.last_index_of(2).unwrap() != 3 { return 55; }
    if q.index_of(99).is_some() or q.last_index_of(99).is_some() { return 56; }
    if not q.contains(3) or q.contains(99) { return 57; }
    if q.find(lambda (const ref int x) => x > 3).unwrap() != 4 { return 58; }
    if q.find(lambda (const ref int x) => x < 0).is_some() { return 59; }
    if not q.remove_value(3) or q.remove_value(3) { return 60; }
    q.retain(lambda (const ref int x) => x != 2);
    if q.length() != 2 or q[0] != 4 or q[1] != 7 { return 61; }

    // insert_at / remove_at / swap_remove_at on a plain deque.
    Deque<int> ins = [1, 2, 3];
    ins.insert_at(0, 0);
    ins.insert_at(4, 4);
    ins.insert_at(2, 9);
    if ins.length() != 6 or ins[0] != 0 or ins[2] != 9 or ins[5] != 4 { return 62; }
    if ins.remove_at(2) != 9 or ins.length() != 5 or ins[2] != 2 { return 63; }
    if ins.remove_at(0) != 0 or ins[0] != 1 { return 64; }
    if ins.remove_at(ins.length() - 1) != 4 or ins.last().unwrap() != 3 { return 65; }
    if ins.swap_remove_at(0) != 1 or ins.length() != 2 or ins[0] != 3 or ins[1] != 2 { return 66; }
    int bad_index = 0;
    try { ins.insert_at(9, 1); } catch (IndexException e) { bad_index += 1; }
    try { auto r = ins.remove_at(9); } catch (IndexException e) { bad_index += 1; }
    try { int x = ins[9]; } catch (IndexException e) { bad_index += 1; }
    try { ins.truncate(-1); } catch (IndexException e) { bad_index += 1; }
    try { auto t = ins.split_off(9); } catch (IndexException e) { bad_index += 1; }
    if bad_index != 5 { return 67; }

    // Ring wraparound: logical order stays intact when head crosses the block end.
    {
        Deque<int> w = new Deque<int>();
        for i in 0..4 { w.push_back(i); }
        if w.capacity() != 4 or w.length() != 4 { return 68; }
        w.push_back(4);                       // grows: capacity 8, order 0..4
        if w.capacity() != 8 or w.length() != 5 { return 69; }
        if w.pop_front().unwrap() != 0 { return 70; }
        if w.pop_front().unwrap() != 1 { return 71; }
        if w.pop_front().unwrap() != 2 { return 72; }
        // head has advanced to 3; logical [3, 4]
        w.push_back(5);
        w.push_back(6);
        w.push_back(7);
        w.push_back(8);                       // last push wraps to slot 0
        if w.length() != 6 or w.capacity() != 8 { return 73; }
        if w[0] != 3 or w[1] != 4 or w[2] != 5 or w[3] != 6 or w[4] != 7 or w[5] != 8 {
            return 74;
        }
        if w.first().unwrap() != 3 or w.last().unwrap() != 8 { return 75; }
        if w.index_of(8).unwrap() != 5 or w.last_index_of(3).unwrap() != 0 { return 76; }
        int[] wa = w.items().to_array();
        if wa.length() != 6 or wa[0] != 3 or wa[5] != 8 { return 77; }
        w.insert_at(2, 50);                   // [3, 4, 50, 5, 6, 7, 8]
        if w.length() != 7 or w[0] != 3 or w[2] != 50 or w[6] != 8 { return 78; }
        if w.remove_at(3) != 5 { return 79; } // [3, 4, 50, 6, 7, 8]
        if w.length() != 6 or w[3] != 6 or w[5] != 8 { return 80; }
        if w.swap_remove_at(1) != 4 { return 81; } // [3, 8, 50, 6, 7]
        if w.length() != 5 or w[1] != 8 or w[4] != 7 { return 82; }
        w.push_front(1);                      // [1, 3, 8, 50, 6, 7]
        if w.length() != 6 or w[0] != 1 or w[5] != 7 { return 83; }
        if w.pop_back().unwrap() != 7 or w.pop_back().unwrap() != 6 { return 84; }
        if w.length() != 4 or w[0] != 1 or w[3] != 50 { return 85; }
        w.truncate(2);                        // [1, 3]
        if w.length() != 2 or w[0] != 1 or w[1] != 3 { return 86; }
        w.truncate(5);
        if w.length() != 2 { return 87; }
        for i in 0..10 { w.push_back(i); }    // growth from the wrapped state
        if w.length() != 12 or w[0] != 1 or w[1] != 3 or w[11] != 9 { return 88; }
        w.retain(lambda (const ref int x) => x >= 3);
        if w.length() != 8 or w[0] != 3 or w[7] != 9 { return 89; }
        if w.index_of(0).is_some() or w.contains(1) { return 90; }
    }

    // truncate/retain edge: empty result resets the ring.
    {
        Deque<int> z = [1, 2, 3];
        z.retain(lambda (const ref int x) => x > 99);
        if not z.is_empty() or z.length() != 0 { return 91; }
        z.push_back(6);
        z.push_front(5);
        if z.length() != 2 or z[0] != 5 or z[1] != 6 { return 92; }
        z.truncate(0);
        if not z.is_empty() or z.pop_front().is_some() { return 93; }
        z.push_back(7);
        if z.length() != 1 or z[0] != 7 { return 94; }
    }

    // SAFETY: the regression driver writes to stdout through C stdio.
    unsafe { puts(c"std deque core ok"); }
    return 0;
}
