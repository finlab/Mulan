unit value_param_copy;

use cstd.stdio;

// A by-value parameter is a value (S06.1.R02): the caller hands over an owned copy, the
// callee may mutate it freely and destroys it on exit. Class handles are retained once
// for the copy and released by the callee; the caller's object is untouched.

unsafe int drops;

class Payload {
    int v;

    Payload(int x) { v = x; }

    // SAFETY: the counter is only touched from the single-threaded test driver.
    ~Payload() { unsafe { drops += 1; } }
}

struct Holder {
    Payload payload;
    int tag;
}

struct Bag {
    byte[] data;
    int tag;
}

void mutate(Holder h) {
    h.payload = new Payload(99);
    h.tag = 7;
}

int read_tag(Holder h) { return h.tag; }

void clear_bag(Bag b) {
    b.data = {};
    b.tag = 9;
}

int main() {
    Holder original = { new Payload(5), 1 };
    mutate(original);
    if (original.tag != 1) { return 1; }
    if (read_tag(original) != 1) { return 2; }

    byte[] bytes = new byte[4];
    Bag bag = { bytes, 3 };
    clear_bag(bag);
    if (bag.tag != 3) { return 3; }
    if (bag.data.length() != 4) { return 4; }
    if (bytes.length() != 4) { return 5; }

    // SAFETY: the counter is only read from the single-threaded test driver.
    unsafe {
        // `mutate` replaced and destroyed its own copy's payload; the caller's payload
        // and the returned copies are still alive. `read_tag`'s copy was released.
        if (drops != 1) { return 10 + drops; }
    }
    original.payload = null;
    // SAFETY: the counter is only read from the single-threaded test driver.
    unsafe {
        if (drops != 2) { return 20 + drops; }
    }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"value param copy ok\n"); }
    return 0;
}
