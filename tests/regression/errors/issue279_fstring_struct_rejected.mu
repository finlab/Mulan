unit issue279_fstring_struct_rejected;

struct S { int v; }

int main() {
    S s = {1};
    String x = f"{s}";
    return 0;
}
