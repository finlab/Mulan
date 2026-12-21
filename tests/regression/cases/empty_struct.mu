unit empty_struct;

use cstd.stdio;

struct Empty { }
struct OnlyZst { Empty a; Empty b; }
struct Holder { byte b; Empty e; int x; }
type Empty4 = Empty[4];

packed struct PackedEmpty { }
nocopy nomove struct Guard {
    ~Guard() { }
}
struct CtorEmpty {
    CtorEmpty() { }
}

#if sizeof(Empty) == 0 { const int ZST_IF = 1; }
#else { const int ZST_IF = 0; }

int predicate_ok<T>() where T: is_pod(T) & copyable(T) & has_default(T) {
    return 1;
}

void say(const char* s) {
    // SAFETY: test output only; s is a static cstring literal.
    unsafe { puts(s); }
}

interface INamed {
    int value() const;
}

struct Named : INamed {
    int value() const { return 7; }
}

variant Maybe {
    None;
    E Empty;
}

union U {
    Empty e;
    int i;
}

class HolderClass {
    Empty e;
    int x;
}

int main() {
    Empty e = {};
    Empty f = Empty();
    Empty g = e;
    g = f;

    if sizeof(Empty) == 0 and alignof(Empty) == 1 { say(c"zst size ok"); }
    if sizeof(OnlyZst) == 0 and alignof(OnlyZst) == 1 { say(c"all-zst ok"); }
    if offsetof(OnlyZst, a) == 0 and offsetof(OnlyZst, b) == 0 { say(c"zst fields ok"); }
    if sizeof(Holder) == 8 and offsetof(Holder, e) == 1 and offsetof(Holder, x) == 4 {
        say(c"holder layout ok");
    }
    if ZST_IF == 1 { say(c"if sizeof ok"); }
    if sizeof(PackedEmpty) == 0 and alignof(PackedEmpty) == 1 { say(c"packed zst ok"); }
    if predicate_ok<Empty>() == 1 { say(c"zst predicates ok"); }

    Guard guard = {};
    CtorEmpty ce = CtorEmpty();

    Holder h = {1, {}, 2};
    if h.x == 2 { say(c"holder init ok"); }

    Empty[4] arr = [];
    if sizeof(arr) == 0 and &arr[0] == &arr[3] { say(c"static array ok"); }
    if sizeof(Empty4) == 0 { say(c"static array sizeof ok"); }

    Empty[] dyn = new Empty[4];
    if dyn.length() == 4 and &dyn[0] == &dyn[3] { say(c"dynamic array ok"); }
    int refs = 0;
    for ref y in arr { refs += 1; }
    if refs == 4 { say(c"zst ref iteration ok"); }

    Empty* p = &arr[0];
    // SAFETY: p points into arr; ZST pointer offsets are no-ops.
    unsafe {
        p = p + 2;
        if p == &arr[0] { say(c"zst pointer ok"); }
        Empty q = p[1];
        if sizeof(q) == 0 { say(c"zst pointer read ok"); }
    }

    Maybe m = Maybe.E(e);
    match m {
        Maybe.E(x): {
            if sizeof(x) == 0 { say(c"variant payload ok"); }
        }
        Maybe.None: { }
    }

    U u = {};
    if sizeof(U) == 4 and u.i == 0 { say(c"union zst member ok"); }

    Named n = {};
    if n.value() == 7 { say(c"zst interface ok"); }

    HolderClass c = new HolderClass();
    c.x = 3;
    if c.x == 3 { say(c"zst class field ok"); }

    return 0;
}
