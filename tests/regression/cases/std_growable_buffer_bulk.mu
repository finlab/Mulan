unit std_growable_buffer_bulk;

use std.mem;

class Gadget {
    public int v;
    public Gadget(int x) { v = x; }
}

int main() {
    GrowableBuffer<int> ints = GrowableBuffer<int>();
    int[] src = [1, 2, 3];
    ints.append(src);
    ints.append(src);
    if ints.length() != 6 or ints.__at(5) != 3 { return 1; }
    int[] all = (move ints).into_array();
    if all.length() != 6 or all[0] != 1 or all[5] != 3 { return 2; }

    GrowableBuffer<String> strs = GrowableBuffer<String>();
    String[] ss = ["a", "bc"];
    strs.append(ss);
    if strs.length() != 2 or strs.last().unwrap() != "bc" { return 3; }

    GrowableBuffer<Gadget> gs = GrowableBuffer<Gadget>();
    Gadget[] srcg = [new Gadget(7), new Gadget(8)];
    gs.append(srcg);
    Gadget[] got = (move gs).into_array();
    if got.length() != 2 or got[0].v != 7 or got[1].v != 8 { return 4; }
    return 0;
}
