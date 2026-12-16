unit new_issue_diagnostics;

interface I { int get() const; void set(int v); }
class Impl : I {
    private int v;
    Impl() { v = 1; }
    public int get() const { return v; }
    public void set(int x) { v = x; }
}

struct Buf {
    private int[4] data;
    ref int operator[](isize i) { return data[i]; }
}

interface A { int f() { return 1; } }
interface B { int f() { return 2; } }
interface C : A, B {}

isize len_of<T>(T[] a) { return a.length(); }

int main() {
    Impl c = new Impl();
    const I view = c;
    view.set(5);
    const Buf b = {};
    int x = b[1];
    int[3] arr = [1, 2, 3];
    isize n = len_of(arr);
    return x + n as int;
}
