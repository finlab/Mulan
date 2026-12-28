unit zero_value;

// `T()` is the zero value of a type: a primitive, a struct, or a type parameter inside a generic.
use cstd.stdio;

struct P {
    int a;
    int* q;
}

class C { }

T zero_of<T>() {
    return T();
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        int bool_zero = if zero_of<bool>() { 1 } else { 0 };
        int double_zero = if zero_of<double>() == 0.0 { 1 } else { 0 };
        printf(c"%d %d %d\n", zero_of<int>(), bool_zero, double_zero);

        P p = P();
        int p_null = if p.q == null { 1 } else { 0 };
        printf(c"%d %d\n", p.a, p_null);

        // a type parameter: the value depends on the instantiation
        printf(c"%d %d\n", zero_of<int>(), zero_of<long>());
        P q = zero_of<P>();
        int q_null = if q.q == null { 1 } else { 0 };
        printf(c"%d %d\n", q.a, q_null);
    }
    return 0;
}
