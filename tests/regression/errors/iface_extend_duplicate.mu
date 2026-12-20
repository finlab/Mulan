unit iface_extend_duplicate;

interface IShow {
    int value() const;
}

struct S : IShow {
    public int value() const { return 1; }
}

extend IShow {
    int extra() const { return this.value(); }
    int extra() const { return this.value() + 1; }
}

int main() {
    S s = {};
    return s.extra();
}
