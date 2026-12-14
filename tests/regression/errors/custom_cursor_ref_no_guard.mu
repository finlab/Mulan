// custom_cursor_ref_no_guard — the same guard requirement applies to the cursor protocol
// (S05.2.R04.11).
unit custom_cursor_ref_no_guard;

struct Counter {
    int i;
    bool next() {
        i = i + 1;
        return i <= 3;
    }
    ref int current() { return i; }
}

struct Source {
    byte _;
    Counter iterator() {
        Counter c = { 0 };
        return c;
    }
}

int main() {
    Source s = {};
    for ref v in s { }
    return 0;
}
