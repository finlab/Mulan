interface Ident {
    int id() const;
}

class Good : Ident {
    int v;
    Good(int x) { v = x; }
    int id() const { return v; }
}

T pass<T>(T x) where T: Ident {
    return x;
}

class Wrap<T> where T: Ident {
    T v;
    Wrap(T x) { v = x; }
    T get() const { return v; }
}

int main() {
    Good g = new Good(1);
    Good h = pass(g);
    Wrap<Good> w = Wrap<Good>(g);
    Good t = w.get();
    return h.id() + t.id() - 2;
}
