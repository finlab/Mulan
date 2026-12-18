unit align_heap;

// S13.3.R02.3: dynamic-array elements follow the RC header, which is at most 8-byte
// aligned, so an align(16) element type cannot be stored there.
align(16) struct Wide {
    int x;
    int y;
}

int main() {
    Wide[] ws = new Wide[2];
    return 0;
}
