unit iface_extend_target_local;

use cstd.stdio;

interface Cell<T> {
    T get();
}

public extend Cell<T> {
    T[] duplicate() move {
        T first = this.get();
        T[] out = new T[2];
        out[0] = first;
        out[1] = first;
        return out;
    }
}

struct Box : Cell<int> {
    public int v;
    Box(int x) { v = x; }
    public int get() { return v; }
}

int main() {
    Box b = Box(5);
    int[] pair = b.duplicate();
    if pair.length() != 2 or pair[0] != 5 or pair[1] != 5 { return 1; }
    // SAFETY: test driver writes to stdout through C stdio.
    unsafe { puts(c"extend target local ok"); }
    return 0;
}
