unit align_slice_init;

// S13.3.R02.3: aggregate initialization of a dynamic array also allocates the element
// area after the 24-byte RC header (at most 8-byte aligned).
align(16) struct Wide {
    int x;
    int y;
}

int main() {
    Wide[] ws = { Wide(1, 2), Wide(3, 4) };
    return 0;
}
