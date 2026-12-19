unit cursor_step_unsupported;
struct Cur {
    int[] data;
    isize at;
    Option<int> next() {
        if at >= data.length() { return None; }
        at += 1;
        return Some(data[at - 1]);
    }
}
int main() {
    Cur c = {};
    c.data = new int[4];
    for x in c step 2 { }
    return 0;
}
