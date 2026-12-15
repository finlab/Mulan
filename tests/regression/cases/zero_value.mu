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
        printf(c"%d %d %d\n", zero_of<int>(), 1 if zero_of<bool>() else 0,
               1 if zero_of<double>() == 0.0 else 0);

        P p = P();
        printf(c"%d %d\n", p.a, 1 if p.q == null else 0);

        // a type parameter: the value depends on the instantiation
        printf(c"%d %d\n", zero_of<int>(), zero_of<long>());
        P q = zero_of<P>();
        printf(c"%d %d\n", q.a, 1 if q.q == null else 0);
    }
    return 0;
}
