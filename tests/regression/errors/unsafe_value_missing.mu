unit unsafe_value_missing;

int main() {
    int x = 1;
    // SAFETY: no unsafe operation; missing value diagnostic test only.
    const int y = unsafe {
        const int t = x;
    };
    return y;
}
