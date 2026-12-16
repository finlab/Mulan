unit struct_dmi_fields;

use cstd.stdio;

struct S {
    const int a = 1;
    const int b = a + 1;
    const int c = this.b * 2;
}

int main() {
    S def = {};
    S partial = { a = 5 };
    S made = S();
    S[2] arr = [];
    // SAFETY: stdout only.
    unsafe {
        printf(c"%d %d %d %d %d %d %d %d\n", def.a, def.b, def.c,
               partial.a, partial.b, partial.c, made.b, arr[1].b);
    }
    return 0;
}
