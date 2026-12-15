struct Box {
    int v;
}

int main() {
    Box[3] arr = [{1}, {2}, {3}];
    int i = 0;
    int j = 1;
    // SAFETY: the author guarantees i and j address different elements
    unsafe {
        Box moved = move arr[i];
        if moved.v != 1 { return 1; }
        return arr[j].v - 2;
    }
}
