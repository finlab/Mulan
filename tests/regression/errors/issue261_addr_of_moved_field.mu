unit issue261_addr_of_moved_field;

struct S { int v; }

int main() {
    S s = {1};
    S t = move s;
    int* p = &s.v;
    return t.v;
}
