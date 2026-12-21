unit interface_static_generic;

interface Factory {
    static T make<T>(T value);
}

struct Box : Factory {
    int value;
    static T make<T>(T value) { return value; }
}

T via<T>(T value) where T: Factory { return T.make(value); }

int main() {
    int x = Box.make(3);
    long y = Box.make<long>(4);
    Box value = {7};
    Box round = via<Box>(value);
    return (x - 3) + ((y as int) - 4) + (round.value - 7);
}
