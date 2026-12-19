unit static_method_value;

use cstd.stdio;

type Show = delegate (int) => int;
type ShowFn = (int) => int;
type ShowNoex = (int) => int noexcept;
type ShowRef = (ref int, int) => int;
type UnsafeFn = unsafe (int) => int;
type SumFn = (int, int) => int;
type PairFn = (int) => Pair<int>;
type CounterOp = delegate (int) => Counter;

int apply(Show f, int v) { return f(v); }

struct Math {
    static int inc(int x) { return x + 1; }
    static int sum(int a, int b = 2) { return a + b; }
    static int add_ref(ref int a, int b) { a += b; return a; }
    static int safe_inc(int x) noexcept { return x + 1; }
    /// # Safety
    /// `x` is an arbitrary integer; this only adds two.
    static unsafe int danger(int x) { return x + 2; }
}

struct Secret {
private:
    static int twice(int x) { return x * 2; }
public:
    static Show callback() { return Secret.twice; }
}

struct Pair<T> {
    T first;
    Pair(T a) { first = a; }
    static Pair<T> of(T value) { return Pair<T>(value); }
}

class Counter {
    int value;
    Counter(int v) { value = v; }
    static Counter make(int v) { return new Counter(v); }
    int get() const { return value; }
}

int main() {
    ShowFn f = Math.inc;
    if f(4) != 5 { return 1; }
    Show d = Math.inc;
    if d(4) != 5 { return 2; }
    if apply(Math.inc, 9) != 10 { return 3; }

    SumFn sum = Math.sum;
    if sum(3, 4) != 7 { return 4; }

    Show cb = Secret.callback();
    if cb(7) != 14 { return 5; }

    PairFn pair = Pair<int>.of;
    Pair<int> p = pair(8);
    if p.first != 8 { return 6; }

    ShowNoex noex = Math.safe_inc;
    if noex(1) != 2 { return 7; }

    ShowRef ref_fn = Math.add_ref;
    int x = 10;
    if ref_fn(x, 5) != 15 or x != 15 { return 8; }

    CounterOp class_op = Counter.make;
    Counter c = class_op(11);
    if c.get() != 11 { return 9; }

    // SAFETY: danger only adds 2 and has no preconditions; puts writes to stdout.
    unsafe {
        UnsafeFn unsafe_inc = Math.danger;
        if unsafe_inc(1) != 3 { return 10; }
        puts(c"static method value ok");
    }
    return 0;
}
