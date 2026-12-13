unit empty_struct_ffi_ptr;

struct Empty { }

extern void touch(Empty* p);

int main() {
    return 0;
}
