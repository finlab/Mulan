// custom_for_ref_unsafe — value iteration over a custom struct container stays safe, while
// a borrowed for-in is allowed inside unsafe (S05.2.R04.11/R04.13).
unit custom_for_ref_unsafe;

struct Buf {
    int v;
    int length() const { return 1; }
    ref int operator[](isize i) { return v; }
}

int main() {
    Buf b = {};
    int seen = 0;
    for x in b { seen += x; }
    // SAFETY: Buf holds its element inline; the loop cannot reallocate it.
    unsafe {
        for ref y in b { y = 3 + seen; }
    }
    return b.v - 3;
}
