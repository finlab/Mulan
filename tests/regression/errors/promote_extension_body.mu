unit promote_extension_body;

struct Inner {
    int v;
    int get() { return v; }
}

struct W {
    Inner inner;
    promote inner;
}

extend W {
    int via_ext() { return this.get(); }
}

int main() {
    return 0;
}
