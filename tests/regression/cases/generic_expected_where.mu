// generic_expected_where — expected result type fills an unbound type parameter before
// where-constraint filtering, so same-signature where overloads select by target type.
unit generic_expected_where;

use cstd.stdio;

interface IA { int a(); }
interface IB { int b(); }

struct A : IA {
    int a() { return 1; }
}

struct B : IB {
    int b() { return 2; }
}

T make<T>() where T: IA { return T(); }
T make<T>() where T: IB { return T(); }

int main() {
    A a = make();
    B b = make();
    if a.a() != 1 or b.b() != 2 { return 1; }
    // SAFETY: the regression driver writes to stdout through C stdio.
    unsafe { puts(c"generic expected where ok"); }
    return 0;
}
