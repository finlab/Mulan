unit main;

use std.hash_map;

struct Key {
    int x;
}

int main() {
    HashMap<Key, int> m = HashMap<Key, int>.with_seed(1ul);
    return 0;
}
