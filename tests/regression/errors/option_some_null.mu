unit option_some_null;

use std.option;

class C { int v; }

int main() {
    Option<C> a = Option<C>.Some(null);
    return 0;
}
