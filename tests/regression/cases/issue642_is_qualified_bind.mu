unit issue642_is_qualified_bind;

use cstd.stdio;

variant V2 { S String; N; }

int test_s(V2 v) {
    return if v is V2.S(s) { 1 } else { 0 };
}

int main() {
    const int a = test_s(V2.S("x"));
    const int b = test_s(V2.N);
    // SAFETY: stdout only.
    unsafe { printf(c"a=%d b=%d\n", a, b); }
    return 0;
}
