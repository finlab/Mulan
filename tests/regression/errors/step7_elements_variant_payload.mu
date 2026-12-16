unit step7_elements_variant_payload;
use std.option;

int main() {
    int[3] a = [1, 2, 3];
    Option<Elements<int>> o = Some(a);
    return 0;
}
