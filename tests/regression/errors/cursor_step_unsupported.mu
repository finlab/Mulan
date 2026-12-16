unit cursor_step_unsupported;
struct Cur {
    int[] data;
    isize at;
    bool next() { if at >= data.length() { return false; } at += 1; return true; }
    int current() { return data[at - 1]; }
}
int main() {
    Cur c = {};
    c.data = new int[4];
    for x in c step 2 { }
    return 0;
}
