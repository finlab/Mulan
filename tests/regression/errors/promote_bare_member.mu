unit promote_bare_member;

struct Inner {
    int v;
    int get() const { return v; }
}

struct W {
    Inner inner;
    promote all inner;
    int via_bare_field() const { return v; }
    int via_bare_call() const { return get(); }
}

int main() {
    return 0;
}
