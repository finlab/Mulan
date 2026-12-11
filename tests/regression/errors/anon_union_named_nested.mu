// Declaring a named union type inside a struct is not part of the member grammar.
unit anon_union_named_nested;

struct S {
    union Inner {
        int x;
    };
}

int main() {
    return 0;
}
