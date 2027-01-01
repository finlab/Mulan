unit enum_variant_const_method;

use std.fmt;

enum E { A, B }

extend E {
    int val() const { return 7; }
}

int main() {
    if E.B.val() != 7 { return 1; }
    if (E.B).val() != 7 { return 2; }
    String a = E.B.to_string();
    String b = (E.B).to_string();
    println(a);
    println(b);
    return 0;
}
