unit const_return_fn;

use cstd.stdio;

// A const-qualified return type (`const char* f()`, `const int f()`) is a type qualifier,
// not a unit-level const declaration.
const char* greeting() {
    return c"hello";
}

const int answer() {
    return 42;
}

const char* pick(bool left) {
    return if left { c"L" } else { c"R" };
}

int main() {
    // SAFETY: printf reads only literals and C string pointers.
    unsafe {
        const char* g = greeting();
        int a = answer();
        printf(c"%s %d %s\n", g, a, pick(false));
        if a != 42 {
            return 1;
        }
    }
    return 0;
}
