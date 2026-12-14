// custom_for_ref_no_guard — a borrowed for-in over a custom struct container requires a
// borrow guard or an unsafe block (S05.2.R04.11).
unit custom_for_ref_no_guard;

struct Buf {
    int v;
    int length() const { return 1; }
    ref int operator[](isize i) { return v; }
}

int main() {
    Buf b = {};
    for ref x in b {
        x = 3;
    }
    return b.v - 3;
}
