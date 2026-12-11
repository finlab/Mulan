// Promoted members inherit the enclosing section's visibility.
unit anon_union_private;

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
    S s = {};
    return s.x;
}
