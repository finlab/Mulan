struct P {
    int x;
    int y;
}

struct Big {
    int a;
    int b;
    int c;
    int d;
}

enum Color { Red = 1, Green = 2, Blue = 3 }
enum SmallColor : byte { A = 200, B = 201 }

union U {
    int i;
    float f;
}

union U3 {
    byte[3] raw;
}

union U5 {
    byte[5] raw;
}

extern int c_add(int a, int b);
extern long c_labs(long v);
extern double c_half(double v);
extern usize c_len(const char* s);
extern int c_p_sum(P p);
extern Color c_next(Color c);
extern SmallColor c_small_next(SmallColor c);
extern int c_small_sum(SmallColor a, SmallColor b);
extern int c_call_mulan_small();
extern U c_make_u(int i);
extern U3 c_make_u3(int i);
extern int c_read_u3(U3 u);
extern U5 c_make_u5(int i);
extern int c_read_u5(U5 u);
extern int c_call_mulan_odd();
extern int printf(const char* fmt, ...);
extern void c_sort(int* data, usize n, unsafe (void*, void*) => int cmp);
extern int c_read_export();
extern int c_big_sum(Big b);
extern Big c_make_big(int seed);
extern int c_call_mulan_add();
extern unsafe (P, int) => int c_get_cb();
extern unsafe (int) => Big c_get_make();
packed struct PackedP {
    public byte a;
    public long b;
    public byte c;
}
union PU {
    int i;
    float f;
}
extern int cp_sum(PackedP p);
extern unsafe (PackedP, int) => int c_get_pcb();
extern unsafe (PU, int) => PU c_get_pucb();
extern int c_vararg_struct_sum(int n, ...);
extern Big c_call_big_cb(unsafe (Big) => Big f, Big x);

/// # Safety
/// Called only by the C helper with a valid struct.
unsafe Big mulan_big_callback(Big b) {
    return Big(b.a + 1, b.b + 2, b.c + 3, b.d + 4);
}

export int mulan_add(int a, int b) noexcept { return a + b; }

export SmallColor mulan_small_next(SmallColor c) noexcept {
    if c == SmallColor.A { return SmallColor.B; }
    return SmallColor.A;
}

export int mulan_counter = 7;

export U3 mulan_make_u3(int i) noexcept {
    U3 u = {};
    u.raw[0] = i as byte;
    u.raw[1] = 1;
    u.raw[2] = 2;
    return u;
}

export int mulan_read_u3(U3 u) noexcept {
    return u.raw[0] as int + u.raw[1] as int + u.raw[2] as int;
}

export U5 mulan_make_u5(int i) noexcept {
    U5 u = {};
    u.raw[0] = i as byte;
    u.raw[1] = 1;
    u.raw[2] = 2;
    u.raw[3] = 3;
    u.raw[4] = 4;
    return u;
}

export int mulan_read_u5(U5 u) noexcept {
    return u.raw[0] as int + u.raw[1] as int + u.raw[2] as int + u.raw[3] as int
        + u.raw[4] as int;
}

int cmp(void* a, void* b) {
    // SAFETY: the C caller passes pointers to int elements (sort contract).
    unsafe {
        int x = *(a as int*);
        int y = *(b as int*);
        return x - y;
    }
}

int main() {
    // SAFETY: every extern call follows the C contract declared above; pointers stay valid.
    unsafe {
        if c_add(20, 22) != 42 { return 1; }
        if c_labs(0 - 5) != 5 { return 2; }
        if c_half(9.0) != 4.5 { return 3; }
        if c_len(c"hello") != 5 { return 4; }
        P p = P(3, 4);
        if c_p_sum(p) != 7 { return 5; }
        if c_next(Color.Red) != Color.Green { return 6; }
        U u = c_make_u(41);
        if u.i != 41 { return 7; }
        if printf(c"%d\n", 42) <= 0 { return 8; }
        int[4] data = [4, 1, 3, 2];
        c_sort(&data[0], 4, cmp as unsafe (void*, void*) => int);
        if data[0] != 1 { return 9; }
        if data[3] != 4 { return 10; }
        if c_read_export() != 7 { return 11; }
        Big big = Big(1, 2, 3, 4);
        if c_big_sum(big) != 10 { return 12; }
        Big made = c_make_big(10);
        if made.a != 10 { return 13; }
        if made.d != 13 { return 14; }
        if c_call_mulan_add() != 42 { return 15; }
        auto cb = c_get_cb();
        if cb(p, 10) != 17 { return 16; }
        auto make = c_get_make();
        Big made2 = make(20);
        if made2.a != 20 or made2.d != 23 { return 17; }
        P q = P(5, 6);
        if c_vararg_struct_sum(2, p, q) != 18 { return 18; }
        U3 u3 = c_make_u3(5);
        if u3.raw[0] as int != 5 or u3.raw[1] as int != 1 or u3.raw[2] as int != 2 {
            return 19;
        }
        if c_read_u3(u3) != 8 { return 20; }
        U5 u5 = c_make_u5(6);
        if u5.raw[0] as int != 6 or u5.raw[4] as int != 4 { return 21; }
        if c_read_u5(u5) != 16 { return 22; }
        if c_read_u3(mulan_make_u3(7)) != 10 { return 23; }
        if c_read_u5(mulan_make_u5(8)) != 18 { return 24; }
        if mulan_read_u3(c_make_u3(9)) != 12 { return 25; }
        if mulan_read_u5(c_make_u5(10)) != 20 { return 26; }
        if c_call_mulan_odd() != 36 { return 27; }
        if c_small_next(SmallColor.A) != SmallColor.B { return 28; }
        if c_small_sum(SmallColor.A, SmallColor.B) != 401 { return 29; }
        if c_call_mulan_small() != 201 { return 30; }
        PackedP pp = { a = 1, b = 2, c = 3 };
        if cp_sum(pp) != 6 { return 31; }
        auto pcb = c_get_pcb();
        if pcb(pp, 4) != 10 { return 32; }
        PU pu = { i = 7 };
        auto pucb = c_get_pucb();
        if pucb(pu, 2).i != 9 { return 33; }
        Big callback_in = Big(1, 2, 3, 4);
        Big callback_out = c_call_big_cb(mulan_big_callback, callback_in);
        if callback_out.a != 2 or callback_out.b != 4 or callback_out.c != 6
            or callback_out.d != 8 {
            return 34;
        }
    }
    return 0;
}