unit batch_generic_variant_376;
use std.option;
int main() {
    Option<int> o = Option<int>();
    if o.is_some() { return 1; }
    return 0;
}
