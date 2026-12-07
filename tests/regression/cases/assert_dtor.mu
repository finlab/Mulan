unit assert_dtor;

use std.debug;

class C {
public:
    ~C() {
        assert(false);
    }
}

int main() {
    C value = new C();
    return 0;
}