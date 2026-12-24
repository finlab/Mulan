unit concurrent_key_not_hashable;
use std.concurrent;
struct Plain { int x; }
int main() {
    ConcurrentMap<Plain, int> map = new ConcurrentMap<Plain, int>();
    return 0;
}
