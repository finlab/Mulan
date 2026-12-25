unit random_default;

use std.random;

int main() {
    Random r = Random();
    if r.next_u64() == 0 { return 0; }
    return 1;
}
