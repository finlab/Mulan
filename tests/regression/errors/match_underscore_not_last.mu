unit match_underscore_not_last;

int f(int x) {
    match x {
        _: { return 1; }
        0: { return 2; }
    }
}

int main() { return f(0); }
