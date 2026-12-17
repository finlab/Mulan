unit ternary_copy;

use cstd.stdio;
use std.string;

unsafe int live;
unsafe int copies;

struct Box {
    String tag;
    Box(String t) {
        tag = t;
        // SAFETY: test counter.
        unsafe { live += 1; }
    }
    ~Box() {
        // SAFETY: test counter.
        unsafe { live -= 1; }
    }
    Box(const ref Box o) {
        tag = o.tag;
        // SAFETY: test counters.
        unsafe {
            live += 1;
            copies += 1;
        }
    }
    Box(move Box o) {
        tag = o.tag;
        o.tag = "";
    }
    void operator=(const ref Box o) {
        tag = o.tag;
    }
    void operator=(move Box o) {
        tag = o.tag;
        o.tag = "";
    }
}

struct Tag {
    String name;
}

int main() {
    // SAFETY: the test uses stdout and its own counters.
    unsafe {
        Box b1 = Box("left");
        Box b2 = Box("right");
        bool c = true;

        Box a = b1 if c else b2;
        printf(c"%s live=%d copies=%d\n", a.tag.cstr(), live, copies);

        c = false;
        a = b1 if c else b2;
        printf(c"%s live=%d copies=%d\n", a.tag.cstr(), live, copies);

        c = true;
        int i = 0;
        while i < 1000 {
            a = b1 if c else b2;
            i = i + 1;
        }
        printf(c"%s live=%d copies=%d\n", a.tag.cstr(), live, copies);

        Tag t1 = {};
        t1.name = "one";
        Tag t2 = {};
        t2.name = "two";
        Tag picked = t1 if c else t2;
        printf(c"%s %s %s\n", picked.name.cstr(), t1.name.cstr(), t2.name.cstr());
    }
    return 0;
}