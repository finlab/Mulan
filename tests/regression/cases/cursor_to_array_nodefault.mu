unit cursor_to_array_nodefault;

use std.cursors;

struct NoDef {
    int v;
    NoDef(int x) { v = x; }
}

struct Source : ICursor<NoDef> {
    int at;
    public Option<NoDef> next() {
        if at >= 2 { return None; }
        at += 1;
        return Some(NoDef(at));
    }
}

int main() {
    Source source = {};
    NoDef[] arr = source.to_array();
    if arr.length() != 2 or arr[0].v != 1 or arr[1].v != 2 { return 1; }
    return 0;
}
