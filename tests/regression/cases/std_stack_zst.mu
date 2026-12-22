// std_stack_zst — zero-sized element type moves through the LIFO API.
unit std_stack_zst;

use cstd.stdio;
use std.stack;

struct Empty { }

int main() {
    Stack<Empty> s = new Stack<Empty>();
    for i in 0..10 {
        s.push(Empty());
    }
    if s.length() != 10 or s.is_empty() { return 1; }
    if not s.peek().is_some() { return 2; }
    if not s.pop().is_some() or s.length() != 9 { return 3; }
    int seen = 0;
    {
        auto it = s.items();
        while it.next() {
            seen += 1;
        }
    }
    if seen != 9 { return 4; }
    for ref x in s.items_mut() {
        seen += 1;
    }
    if seen != 18 { return 5; }
    Stack<Empty> copy = s.clone();
    if copy.length() != 9 { return 6; }
    copy.clear();
    s.clear();
    if not s.is_empty() or not copy.is_empty() { return 7; }
    // SAFETY: the regression driver writes to stdout through C stdio.
    unsafe { puts(c"std stack zst ok"); }
    return 0;
}
