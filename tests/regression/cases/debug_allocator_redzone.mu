unit debug_allocator_redzone;

// The debug allocator keeps redzones around every allocation; an out-of-bounds write must be
// reported on free instead of silently corrupting another object.
int main() {
    int[] xs = new int[1];
    xs[0] = 1;
    // SAFETY: deliberate out-of-bounds write to verify the debug allocator.
    unsafe {
        int* p = &xs[0];
        p[1] = 2;
    }
    return 0;
}
