unit cursor_adapter_by_value;

use cstd.stdio;
use std.cursors;
use std.string;
use std.vector;

int take_count(TakeRefCursor<String, VectorItemsCursor<String>> c) {
    int n = 0;
    while c.next() {
        n += 1;
    }
    return n;
}

// An adapter cursor temporary passed by value transfers its borrow guard to the callee;
// the caller's temporary must not release the same guard again.
int main() {
    Vector<String> sv = ["a", "b"];
    String one = ",".join(sv.items().take(1));
    String mapped = ",".join(
        sv.items().map(lambda (const ref String x) => x.to_string()));
    int via_take = take_count(sv.items().take(2));
    // SAFETY: probe driver prints through C stdio.
    unsafe {
        printf(c"one=%s mapped=%s take=%d\n", one.cstr(), mapped.cstr(), via_take);
    }
    return 0;
}
