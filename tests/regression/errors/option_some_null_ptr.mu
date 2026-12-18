unit option_some_null_ptr;

use std.option;

int main() {
    Option<int*> a = Option<int*>.Some(null);
    return 0;
}
