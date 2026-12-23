// std_queue_zst — zero-sized element type moves through the FIFO API.
unit std_queue_zst;

use cstd.stdio;
use std.queue;

struct Empty { }

int main() {
    Queue<Empty> q = new Queue<Empty>();
    for i in 0..10 {
        q.push(Empty());
    }
    if q.length() != 10 or q.is_empty() { return 1; }
    if not q.peek().is_some() { return 2; }
    if not q.pop().is_some() or q.length() != 9 { return 3; }
    int seen = 0;
    {
        auto it = q.items();
        while it.next() {
            seen += 1;
        }
    }
    if seen != 9 { return 4; }
    for ref x in q.items_mut() {
        seen += 1;
    }
    if seen != 18 { return 5; }
    Queue<Empty> copy = q.clone();
    if copy.length() != 9 { return 6; }
    copy.clear();
    q.clear();
    if not q.is_empty() or not copy.is_empty() { return 7; }
    // SAFETY: the regression driver writes to stdout through C stdio.
    unsafe { puts(c"std queue zst ok"); }
    return 0;
}
