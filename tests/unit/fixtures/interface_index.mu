interface IGet {
    int operator[](isize i) const;
}

interface IRef {
    ref int operator[](isize i);
}

class Getter : IGet {
    int v;

    Getter(int x) { v = x; }
    int operator[](isize i) const { return v; }
}

class RefGetter : IRef {
    int v;

    RefGetter(int x) { v = x; }
    int get() const { return v; }
    ref int operator[](isize i) { return v; }
}

int main() {
    Getter g = new Getter(5);
    IGet ig = g;
    if ig[0] != 5 { return 1; }

    RefGetter r = new RefGetter(7);
    IRef ir = r;
    // SAFETY: ir refers to the live RefGetter object
    unsafe {
        if ir[0] != 7 { return 2; }
        ir[0] = 9;
    }
    if r.get() != 9 { return 3; }
    return 0;
}