unit issue260_guard_after_unguarded;

int main() {
    int v = 0;
    bool c = true;
    int r = match v {
        0: 1;
        0 if c: 2;
        else: 3;
    };
    return r;
}
