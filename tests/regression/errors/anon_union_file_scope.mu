// Unit-scope anonymous unions are not part of 0.1; use a named union variable.
unit anon_union_file_scope;

union {
    int i;
    float f;
}

int main() {
    return 0;
}
