// union_read_paths.mu — validity-sensitive union members need 'unsafe' on every read path
unit union_read_paths;

struct P {
    bool b;
    int get() const { return 7; }
}

union U {
    bool[4] bs;
    int* ps;
    P p;
    int i;
}

int main() {
    U u = {};
    // SAFETY: every read below targets bytes this test initialized itself.
    unsafe {
        u.i = 0;
        if u.bs[0] { return 1; }

        u.i = 0;
        if u.ps != null { return 2; }

        u.i = 0;
        int n = 0;
        for b in u.bs { if b { n += 1; } }
        if n != 0 { return 3; }

        u.i = 0;
        bool moved = move u.bs[0];
        if moved { return 4; }

        int word = 0;
        u.ps = &word;
        u.ps += 1;
        if u.p.get() != 7 { return 5; }
    }
    return 0;
}
