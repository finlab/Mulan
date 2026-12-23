// std_deque_zst — zero-sized element type moves through the logical-order API.
unit std_deque_zst;

use cstd.stdio;
use std.deque;

struct Empty { }

int main() {
    Deque<Empty> d = new Deque<Empty>();
    for i in 0..10 {
        d.push_back(Empty());
    }
    d.push_front(Empty());
    if d.length() != 11 or d.is_empty() { return 1; }
    if not d.first().is_some() { return 2; }
    if not d.pop_front().is_some() or d.length() != 10 { return 3; }
    if not d.pop_back().is_some() or d.length() != 9 { return 4; }
    d.insert_at(0, Empty());
    d.insert_at(d.length(), Empty());
    d.remove_at(1);
    if d.length() != 10 { return 5; }
    int seen = 0;
    {
        auto it = d.items();
        while it.next() {
            seen += 1;
        }
    }
    if seen != 10 { return 6; }
    for ref x in d.items_mut() {
        seen += 1;
    }
    if seen != 20 { return 7; }
    Deque<Empty> copy = d.clone();
    if copy.length() != 10 { return 8; }
    d.retain(lambda (const ref Empty x) => false);
    if not d.is_empty() { return 9; }
    d.push_back(Empty());
    if d.length() != 1 { return 10; }
    copy.clear();
    d.clear();
    if not d.is_empty() or not copy.is_empty() { return 11; }
    // SAFETY: the regression driver writes to stdout through C stdio.
    unsafe { puts(c"std deque zst ok"); }
    return 0;
}
