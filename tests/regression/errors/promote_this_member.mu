unit promote_this_member;

struct Inner {
    int v;
    int get() const { return v; }
}

struct W {
    Inner inner;
    promote all inner;
    int via_this() const { return this.get(); }
    int via_paren_this() const { return (this).get(); }
    int via_this_field() const { return this.v; }
}

int main() {
    return 0;
}
