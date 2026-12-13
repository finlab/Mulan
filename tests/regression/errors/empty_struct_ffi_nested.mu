unit empty_struct_ffi_nested;

struct Empty { }
struct Wrapper { Empty e; int x; }

extern void take(Wrapper w);

int main() {
    return 0;
}
