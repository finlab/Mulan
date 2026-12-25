unit variant_nested_alignment;

use cstd.stdio;

variant Payload {
    None;
    Wide isize;
}

struct Holder {
    bool flag;
    Payload payload;
    long tail;
    int last;
}

Holder make_holder(isize value) {
    Holder h = Holder();
    h.flag = true;
    h.payload = Payload.Wide(value);
    h.tail = 123456789;
    h.last = 7;
    return h;
}

int main() {
    Holder h = make_holder(42);
    if not h.flag or h.tail != 123456789 or h.last != 7 { return 1; }
    match h.payload {
        Payload.Wide(value): { if value != 42 { return 2; } }
        Payload.None: { return 3; }
    }
    Holder[2] copies = [h, make_holder(43)];
    if not copies[0].flag or copies[0].tail != 123456789 or copies[0].last != 7 { return 4; }
    match copies[0].payload {
        Payload.Wide(value): { if value != 42 { return 5; } }
        Payload.None: { return 6; }
    }
    match copies[1].payload {
        Payload.Wide(value): { if value != 43 { return 7; } }
        Payload.None: { return 8; }
    }
    // SAFETY: test-driver output through C stdio.
    unsafe { puts(c"variant nested alignment ok"); }
    return 0;
}
