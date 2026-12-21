unit cursor_next_result;

use std.result;

struct C {
    public Result<int, int> next() { return Ok(1); }
}

int main() {
    C c = {};
    for x in c { }
    return 0;
}
