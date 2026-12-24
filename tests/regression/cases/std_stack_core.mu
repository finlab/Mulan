// std_stack_core — Stack<T> LIFO task API, cursor order, guards, and construction.
unit std_stack_core;

use cstd.stdio;
use std.stack;
use std.cursors;
use std.algorithm;

int const_sum(const ref Stack<int> s) {
    int total = 0;
    for const ref x in s.items() {
        total += x;
    }
    return total;
}

int const_top(const ref Stack<int> s) {
    return s.peek().unwrap();
}

int bump_refs(Stack<int> s) {
    int total = 0;
    for ref x in s.items_mut() {
        x += 1;
        total += x;
    }
    return total;
}

// Returns a cursor after its Stack handle is gone: the cursor keeps the state alive.
StackItemsCursor<int> orphan_cursor() {
    Stack<int> s = [7, 8, 9];
    auto it = s.items();
    return move it;
}

int main() {
    Stack<int> empty = new Stack<int>();
    if not empty.is_empty() or empty.length() != 0 { return 1; }
    if empty.pop().is_some() or empty.peek().is_some() { return 2; }
    Stack<int> empty_list = [];
    if not empty_list.is_empty() { return 34; }

    // push/pop/peek touch the back slot; pop order is LIFO.
    Stack<int> s = Stack<int>.with_capacity(8);
    if s.capacity() != 8 or s.length() != 0 { return 3; }
    s.push(1);
    s.push(2);
    s.push(3);
    if s.length() != 3 or s.peek().unwrap() != 3 { return 4; }
    if s.pop().unwrap() != 3 or s.peek().unwrap() != 2 { return 5; }
    if s.pop().unwrap() != 2 or s.pop().unwrap() != 1 or s.pop().is_some() { return 6; }
    if not s.is_empty() { return 7; }

    // Elements conversion pushes in iteration order: the last element is the top.
    Stack<int> lit = [4, 5, 6];
    if lit.length() != 3 or lit.peek().unwrap() != 6 { return 8; }
    if const_sum(lit) != 15 { return 9; }
    if const_top(lit) != 6 { return 28; }
    int[] arr = lit.items().to_array();
    if arr.length() != 3 or arr[0] != 6 or arr[2] != 4 { return 10; }

    // Handle assignment shares storage; clone is independent.
    Stack<int> same = lit;
    same.push(7);
    if lit.length() != 4 or lit.peek().unwrap() != 7 { return 11; }
    Stack<int> copy = lit.clone();
    copy.pop();
    if lit.length() != 4 or copy.length() != 3 or copy.peek().unwrap() != 6 { return 12; }

    // items_mut writes elements in place through the LIFO cursor.
    if bump_refs(copy) != 18 { return 13; }
    if copy.pop().unwrap() != 7 or copy.peek().unwrap() != 6 { return 14; }

    // Active cursors block structural edits; peek and length still work.
    {
        auto it = lit.items();
        int blocked = 0;
        try { lit.push(9); } catch (BorrowConflictException e) { blocked += 1; }
        try { auto p = lit.pop(); } catch (BorrowConflictException e) { blocked += 1; }
        try { lit.clear(); } catch (BorrowConflictException e) { blocked += 1; }
        if blocked != 3 { return 15; }
        if lit.peek().unwrap() != 7 or lit.length() != 4 { return 16; }
    }
    lit.push(8);
    if lit.length() != 5 or lit.peek().unwrap() != 8 { return 17; }

    // Cursor copies keep the guard count; after both die edits succeed again.
    {
        auto it2 = lit.items();
        {
            auto it3 = it2;
            int blocked = 0;
            try { lit.push(9); } catch (BorrowConflictException e) { blocked += 1; }
            if blocked != 1 { return 18; }
        }
        int still = 0;
        try { lit.push(9); } catch (BorrowConflictException e) { still += 1; }
        if still != 1 { return 19; }
    }
    lit.push(9);
    if lit.length() != 6 { return 20; }

    // The mutable cursor is exclusive against other cursors and structural edits.
    {
        auto mut_it = lit.items_mut();
        int blocked = 0;
        try { auto r = lit.items(); } catch (BorrowConflictException e) { blocked += 1; }
        try { lit.push(10); } catch (BorrowConflictException e) { blocked += 1; }
        if blocked != 2 { return 21; }
    }

    // Cursor position checks: current() before next() and after exhaustion.
    {
        auto it4 = lit.items();
        int bad = 0;
        try { int v = it4.current(); } catch (IndexException e) { bad += 1; }
        if bad != 1 { return 22; }
        int n = 0;
        while it4.next() { n += 1; }
        if n != 6 or it4.next() { return 23; }
    }

    // Cursor copy assignment and acquire_* guard entries keep counts balanced.
    {
        Stack<int> gs = [1, 2, 3];
        {
            auto it_a = gs.items();
            {
                auto it_b = gs.items();
                it_b = it_a;
                int blocked = 0;
                try { gs.push(4); } catch (BorrowConflictException e) { blocked += 1; }
                if blocked != 1 { return 29; }
            }
            int still = 0;
            try { gs.push(4); } catch (BorrowConflictException e) { still += 1; }
            if still != 1 { return 30; }
        }
        {
            StackBorrowGuard<int> g = gs.acquire_read();
            int blocked = 0;
            try { gs.pop(); } catch (BorrowConflictException e) { blocked += 1; }
            if blocked != 1 { return 31; }
        }
        {
            StackBorrowGuard<int> w = gs.acquire_write();
            int blocked = 0;
            try { auto r = gs.items(); } catch (BorrowConflictException e) { blocked += 1; }
            try { gs.clear(); } catch (BorrowConflictException e) { blocked += 1; }
            if blocked != 2 { return 32; }
        }
        gs.push(4);
        if gs.length() != 4 { return 33; }
    }

    // A cursor keeps the shared storage alive after the Stack handle is gone.
    {
        StackItemsCursor<int> orphan = orphan_cursor();
        int seq = 0;
        while orphan.next() {
            seq = seq * 10 + orphan.current();
        }
        if seq != 987 or orphan.next() { return 35; }
    }

    // Moving a cursor transfers its guard; the moved-from cursor releases nothing.
    {
        Stack<int> ms = [1, 2, 3];
        {
            auto it_a = ms.items();
            auto it_b = move it_a;
            int blocked = 0;
            try { ms.push(4); } catch (BorrowConflictException e) { blocked += 1; }
            if blocked != 1 { return 36; }
            int n = 0;
            while it_b.next() { n += 1; }
            if n != 3 { return 37; }
        }
        ms.push(4);
        if ms.length() != 4 { return 38; }
    }

    // clear destroys elements and keeps capacity.
    const isize cap = lit.capacity();
    lit.clear();
    if lit.length() != 0 or lit.capacity() != cap { return 24; }
    lit.push(1);
    if lit.pop().unwrap() != 1 { return 25; }

    // Negative capacity is rejected.
    int rejected = 0;
    try { auto bad_stack = Stack<int>.with_capacity(-1); } catch (InvalidOperationException e) {
        rejected = 1;
    }
    if rejected != 1 { return 26; }

    // Terminal algorithms consume the LIFO cursor chain.
    Stack<int> chain = [1, 2, 3, 4];
    int total = chain.items().fold(0, lambda (int acc, const ref int x) => acc * 10 + x);
    if total != 4321 { return 27; }

    // SAFETY: the regression driver writes to stdout through C stdio.
    unsafe { puts(c"std stack core ok"); }
    return 0;
}
