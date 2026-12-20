unit iface_extend_move_class;

interface IShow {
    int value() const;
}

class Widget : IShow {
    public int v;
    public Widget(int x) { v = x; }
    public int value() const { return v; }
}

extend IShow {
    int consume() move { return 0; }
}

int main() {
    Widget widget = new Widget(3);
    return widget.consume();
}
