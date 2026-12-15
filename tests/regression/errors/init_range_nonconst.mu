unit init_range_nonconst;

int main() {
    int lo = 1;
    int[4] a = [lo..4];
    return a[0];
}
