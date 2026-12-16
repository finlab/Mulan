unit unsafe_value_nested;

int main() {
    int x = 1;
    // SAFETY: no unsafe operation; nested value block diagnostic test only.
    unsafe {
        // SAFETY: no unsafe operation.
        const int y = unsafe { x };
    }
    return 0;
}
