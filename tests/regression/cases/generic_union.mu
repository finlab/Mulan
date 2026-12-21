// generic_union.mu — generic unions: type/value parameters, init, layout, recursion
unit generic_union;

use cstd.stdio;

union Slot<T> {
    T value;
    byte[8] raw;
}

union Bytes<N: isize> {
    byte[N] raw;
    int word;
}

union Node<T> {
    Node<T>* next;
    T value;
}

interface Tag {
    int tag() const;
}

struct Tagger : Tag {
    int t;
    int tag() const { return t; }
}

union Constrained<T> where T: Tag {
    T value;
}

int main() {
    // SAFETY: the test driver only reads its own values and writes stdout.
    unsafe {
        Slot<int> a = { value = 7 };
        if a.value != 7 { puts(c"named type-param member"); return 1; }

        Slot<float> b = { 1.5 };
        if b.value != 1.5 { puts(c"positional type-param member"); return 2; }

        if sizeof(Slot<int>) as int != 8 { puts(c"Slot<int> layout"); return 3; }

        Bytes<8> c = {};
        Bytes<4> d = {};
        if sizeof(Bytes<8>) as int != 8 { puts(c"Bytes<8> layout"); return 4; }
        if sizeof(Bytes<4>) as int != 4 { puts(c"Bytes<4> layout"); return 5; }
        if c.word != 0 { puts(c"zero init"); return 6; }

        Node<int> n = { value = 3 };
        if n.value != 3 { puts(c"named non-first member"); return 7; }
        if sizeof(n) as int != sizeof(void*) as int { puts(c"Node layout"); return 8; }

        Tagger t = { 5 };
        Constrained<Tagger> k = { value = t };
        if k.value.tag() != 5 { puts(c"constraint binding"); return 9; }

        puts(c"generic union ok");
    }
    return 0;
}
