// generic_bounds.mu — interface operator constraints and builtin/user operators
unit generic_bounds;

use cstd.stdio;

interface IAdd {
    static Self operator+(Self a, Self b);
}

interface IOrder {
    static bool operator<(Self a, Self b);
}

struct Money : IAdd, IOrder {
    long cents;

    static Money operator+(Money a, Money b) {
        return Money(a.cents + b.cents);
    }

    static bool operator<(Money a, Money b) {
        return a.cents < b.cents;
    }
}

T sum2<T>(T a, T b) where T: IAdd { return a + b; }

T max2<T>(T a, T b) where T: IOrder { return if a < b { b } else { a }; }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Money m = {10};
        Money n = {32};
        Money r = sum2<Money>(m, n);
        Money hi = max2<Money>(m, n);

        if r.cents == 42 and hi.cents == 32 { puts(c"generic bounds ok"); }
    }
    return 0;
}
