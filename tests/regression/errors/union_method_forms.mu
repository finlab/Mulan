// Banned union member forms get targeted diagnostics (03 S03.4.R02).
unit union_method_forms;

union U {
    ~U() {}
    int i;
    static int f() { return 1; }
    int operator+(int rhs) { return rhs; }
    private int hidden;
}

int main() {
    return 0;
}
