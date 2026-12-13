unit empty_struct_ptrdiff;

struct Empty { }

int main() {
    Empty a = {};
    Empty b = {};
    Empty* p = &a;
    Empty* q = &b;
    // SAFETY: the front end must reject the element difference.
    unsafe {
        isize d = p - q;
        return d as int;
    }
}
