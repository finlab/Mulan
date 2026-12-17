unit ref_capture_array_escape_386;
type Fn = delegate () => int;
int main() {
    Fn[2] fns = [];
    int i = 0;
    while i < 2 {
        int x = i + 10;
        fns[i] = lambda [ref x] () => x;
        i += 1;
    }
    return 0;
}
