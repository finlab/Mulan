// A union-struct cycle stored by value has no finite layout.
unit rec_union_struct;

union U { S s; int x; }
struct S { U u; }

int main() { return 0; }
