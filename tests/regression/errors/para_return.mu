unit para_return;

// S16.2.R01.3: a `return` cannot leave a `para` section.
void f() {
    para { { return; } }
}

int main() {
    f();
    return 0;
}
