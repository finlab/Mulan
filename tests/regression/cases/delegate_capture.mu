unit delegate_capture;

use cstd.stdio;

type Get = delegate () => int;
type Acc = delegate (int) => void;

unsafe int live_count;

int LiveCount() {
    // SAFETY: the test driver owns this counter.
    unsafe { return live_count; }
}

class Live {
    int t;
    Live() {
        t = 3;
        // SAFETY: the test driver owns this counter.
        unsafe { live_count = live_count + 1; }
    }
    ~Live() {
        // SAFETY: the test driver owns this counter.
        unsafe { live_count = live_count - 1; }
    }
    int tag() { return t; }
}

Get make(int v) {
    // By value: the environment is heap allocated, so the delegate outlives this call.
    return lambda [v] () => v * 2;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        // By value: the lambda sees its own copy.
        int x = 7;
        Get g = lambda [x] () => x;
        x = 99;
        if g() != 7 { puts(c"copy"); return 1; }

        // By value of an RC value: the environment takes its own reference.
        String s = "hello";
        Get slen = lambda [s] () => s.length() as int;
        s = "";
        if slen() != 5 { puts(c"string capture"); return 2; }

        // By reference: writes reach the captured variable.
        int total = 0;
        Acc add = lambda [ref total] (int v) => { total = total + v; };
        add(1);
        add(4);
        if total != 5 { puts(c"write back"); return 3; }

        // A ref capture of caller storage: the out-parameter pattern.
        int out = 0;
        {
            Acc set = lambda [ref out] (int v) => { out = v * 3; };
            set(5);
        }
        if out != 15 { puts(c"out param"); return 4; }

        // Escaping by value is safe.
        Get m = make(21);
        if m() != 42 { puts(c"escape"); return 5; }

        // Nested: the inner lambda captures the outer capture.
        int base = 5;
        Get outer = lambda [base] () => {
            Get inner = lambda [base] () => base + 1;
            return inner();
        };
        if outer() != 6 { puts(c"nested"); return 6; }

        // Capture by value of a class reference keeps the object alive.
        Live a = new Live();
        Get id = lambda [a] () => a.tag();
        a = null;
        if id() != 3 { puts(c"class capture"); return 7; }
        id = null;
        if LiveCount() != 0 { puts(c"class release"); return 8; }

        puts(c"delegate capture ok");
    }
    return 0;
}