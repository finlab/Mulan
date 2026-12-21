unit issue446_for_const_ref_value;

use cstd.stdio;

struct Box {
    int[3] data;
    Box() { data[0] = 1; data[1] = 2; data[2] = 3; }
    isize length() const { return 3; }
    int operator[](isize i) const { return data[i]; }
    ref int operator[](isize i) { return data[i]; }
}

class CBox {
public:
    int[3] data;
    CBox() { data[0] = 4; data[1] = 5; data[2] = 6; }
    isize length() const { return 3; }
    int operator[](isize i) const { return data[i]; }
    ref int operator[](isize i) { return data[i]; }
}

int main() {
    Box b = Box();
    int total = 0;
    // SAFETY: the test owns `b` and does not escape the borrowed binding.
    unsafe {
        for ref x in b {
            x += 10;
            total += x;
        }
    }
    if total != 36 { return 1; }
    int const_total = 0;
    const ref Box cb = b;
    // SAFETY: the test owns `b` and only reads through the const view.
    unsafe {
        for const ref x in cb {
            const_total += x;
        }
    }
    if const_total != 36 { return 2; }
    CBox c = new CBox();
    int ctotal = 0;
    for const ref x in c {
        ctotal += x;
    }
    if ctotal != 15 { return 3; }
    // SAFETY: the test prints through C stdio.
    unsafe { puts(c"for const ref value ok"); }
    return 0;
}
