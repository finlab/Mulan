unit return_lifetime;

use cstd.stdio;

// Returning a local class handle / variant / delegate transfers one owned reference to the
// caller, and a match expression's arm value owns a payload binding.
unsafe int live;
unsafe int env_live;

class Box {
    public int id;
    Box(int x) {
        id = x;
        // SAFETY: the test driver owns this counter.
        unsafe { live += 1; }
    }
    ~Box() {
        // SAFETY: the test driver owns this counter.
        unsafe { live -= 1; }
    }
}

Box make_local() {
    Box b = new Box(2);
    return b;
}

variant Opt {
    Some Box;
    None;
}

Opt pass_through() {
    Opt o = Opt.Some(new Box(1));
    return o;
}

Box pick(Opt o) {
    return match o {
        Opt.Some(b): b;
        Opt.None: new Box(99);
    };
}

class Env {
    public int tag;
    Env(int t) {
        tag = t;
        // SAFETY: the test driver owns this counter.
        unsafe { env_live += 1; }
    }
    ~Env() {
        // SAFETY: the test driver owns this counter.
        unsafe { env_live -= 1; }
    }
}

type Get = delegate () => int;

Get make_callback() {
    Env e = new Env(7);
    Get d = lambda [e] () => e.tag;
    return d;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        {
            Box l = make_local();
            if l.id != 2 or live != 1 { puts(c"class"); return 1; }
        }
        if live != 0 { puts(c"class release"); return 2; }

        {
            Opt r = pass_through();
            if live != 1 { puts(c"variant"); return 3; }
            match r {
                Opt.Some(b): {
                    if b.id != 1 { puts(c"payload"); return 4; }
                }
                Opt.None: { }
            }
        }
        if live != 0 { puts(c"variant release"); return 5; }

        {
            Box b = pick(Opt.Some(new Box(3)));
            if b.id != 3 or live != 1 { puts(c"match"); return 6; }
        }
        if live != 0 { puts(c"match release"); return 7; }

        {
            Get g = make_callback();
            if env_live != 1 { puts(c"delegate"); return 8; }
            if g() != 7 { puts(c"callback"); return 9; }
        }
        if env_live != 0 { puts(c"delegate release"); return 10; }

        puts(c"return lifetime ok");
    }
    return 0;
}
