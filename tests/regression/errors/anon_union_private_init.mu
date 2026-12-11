// Positional initialization must not bypass a private anonymous union member.
unit anon_union_private_init;

struct S {
    private:
    union {
        int x;
        float y;
    };
    public:
    int tag;
}

int main() {
    S s = {{1}};
    s.tag = 2;
    return s.tag;
}
