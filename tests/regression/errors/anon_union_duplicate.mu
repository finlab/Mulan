// A promoted name must not collide with a direct field of the enclosing aggregate.
unit anon_union_duplicate;

struct S {
    int x;
    union {
        int x;
        float y;
    };
}

int main() {
    S s = {};
    return s.x;
}
