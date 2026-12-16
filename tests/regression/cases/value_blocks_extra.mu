unit value_blocks_extra;
struct Box { int x; }
int main() {
    Box b = { 0 };
    int[2] arr = [0, 0];
    // SAFETY: no unsafe operation; assignment target tests only.
    b.x = unsafe { 4 + 1 };
    // SAFETY: no unsafe operation.
    arr[1] = unsafe { 7 };
    if b.x != 5 or arr[1] != 7 { return 1; }
    return 0;
}
