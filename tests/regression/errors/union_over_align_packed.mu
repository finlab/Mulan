// A packed union still requires packed_safe members, so an over-aligned member is rejected.
unit union_over_align_packed;

align(16) struct Aligned {
    int x;
}

packed union U {
    Aligned a;
    byte b;
}

int main() {
    return 0;
}
