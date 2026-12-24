unit step7_null_dynamic_array;

struct Holder { int[] xs; }

int main() {
    Holder h = {};
    int caught = 0;
    try {
        isize n = h.xs.length();
        if n < 0 { return 9; }
    } catch (NullReferenceException e) { caught += 1; }
    try {
        int v = h.xs[0];
        if v == 1 { return 9; }
    } catch (NullReferenceException e) { caught += 1; }
    try {
        for x in h.xs { if x == 1 { return 9; } }
    } catch (NullReferenceException e) { caught += 1; }
    if caught != 3 { return 1; }
    return 0;
}
