unit iface_generic_constraint;

interface IMarker {
    int id();
}

interface I<T> where T: IMarker {
    T get();
}

struct Bad {
    Bad get() { return Bad(); }
}

struct Use : I<Bad> {
    Bad get() { return Bad(); }
}

int main() {
    return 0;
}
