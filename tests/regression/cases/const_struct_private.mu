unit const_struct_private;

use cstd.stdio;

const struct Counter {
private:
    int value;

    private void set(int next) {
        value = next;
    }

public:
    Counter(int start) {
        set(start);
    }

    int get() const { return value; }
}

int main() {
    Counter c = Counter(41);
    // SAFETY: stdout only.
    unsafe { printf(c"%d\n", c.get()); }
    if c.get() == 41 { return 0; }
    return 1;
}
