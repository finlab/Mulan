// `void*` carries no element size, so pointer arithmetic on it is not defined.
unit void_ptr_arith;

int main() {
    void* p = null;
    p = p + 1;
    return 0;
}
