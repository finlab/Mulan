// anonymous_union.mu — anonymous unions: promotion, layout, init, nesting, generics
unit anonymous_union;

use cstd.stdio;

struct Variant3 {
    union {
        int i;
        float f;
        byte b;
    };
    int tag;
}

struct Pair {
    int a;
    int b;
}

struct Nested {
    byte lead;
    union {
        Pair pair;
        long word;
    };
    byte tail;
}

union Outer {
    union {
        int i;
        byte b;
    };
    long wide;
}

struct Deep {
    union {
        union {
            int a;
            short narrow;
        };
        long wide;
    };
    int tag;
}

struct WithMethod {
    union {
        int x;
        float y;
    };
    int get() const { return x; }
    void set(int v) { x = v; }
}

struct Box<T> {
    union {
        T value;
        byte[8] raw;
    };
    int tag;
}

int main() {
    // SAFETY: the test driver only writes its own values and stdout.
    unsafe {
        Variant3 v = {{7}};
        if v.i != 7 or v.tag != 0 { puts(c"positional init"); return 1; }
        v.f = 1.5;
        if v.f != 1.5 { puts(c"promoted write"); return 2; }
        v.tag = 3;
        if v.tag != 3 { puts(c"tag"); return 3; }
        if sizeof(Variant3) as int != 8 { puts(c"Variant3 layout"); return 4; }

        Nested n = {};
        n.lead = 1;
        n.pair.a = 2;
        n.pair.b = 3;
        n.tail = 4;
        if n.lead as int + n.pair.a + n.pair.b + n.tail as int != 10 {
            puts(c"nested struct member");
            return 5;
        }
        if sizeof(Nested) as int != 24 { puts(c"Nested layout"); return 6; }
        if offsetof(Nested, pair) as int != 8 { puts(c"pair offset"); return 7; }
        if offsetof(Nested, tail) as int != 16 { puts(c"tail offset"); return 8; }

        Outer o = {};
        o.i = 9;
        if o.i != 9 { puts(c"union in union"); return 9; }
        o.wide = 11;
        if o.wide != 11 { puts(c"union sibling"); return 10; }
        if sizeof(Outer) as int != 8 { puts(c"Outer layout"); return 11; }

        Deep d = {};
        d.a = 12;
        if d.a != 12 { puts(c"deep promotion"); return 12; }
        d.narrow = 5;
        if d.narrow as int != 5 { puts(c"deep narrow"); return 13; }
        if offsetof(Deep, narrow) as int != 0 { puts(c"deep offset"); return 14; }

        WithMethod m = {};
        m.set(21);
        if m.get() != 21 { puts(c"implicit this"); return 15; }
        WithMethod* mp = &m;
        mp->x = 22;
        if mp->x != 22 { puts(c"arrow promotion"); return 16; }
        if offsetof(WithMethod, x) as int != 0 { puts(c"method offset"); return 17; }

        Box<int> box = {};
        box.value = 31;
        if box.value != 31 { puts(c"generic promoted"); return 18; }
        if sizeof(Box<int>) as int != 12 { puts(c"Box layout"); return 19; }

        puts(c"anonymous union ok");
    }
    return 0;
}
