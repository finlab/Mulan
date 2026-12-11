// A class has managed semantics; anonymous unions are struct/union members only.
unit anon_union_in_class;

class C {
    union {
        int x;
        float y;
    };
}

int main() {
    C c = new C();
    return 0;
}
