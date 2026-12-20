unit iface_extend_dynamic;

interface IShow {
    int value() const;
}

class Widget : IShow {
    public int v;
    public Widget(int x) { v = x; }
    public int value() const { return v; }
}

extend IShow {
    int doubled() const { return this.value() * 2; }
}

int main() {
    Widget widget = new Widget(3);
    dynamic IShow view = widget;
    return view.doubled();
}
