unit vector_class_element;

use std.vector;

class Widget {
public:
    int v;
    Widget(int x) { v = x; }
}

int main() {
    Vector<Widget> v = Vector<Widget>();
    Widget w = new Widget(5);
    v.push_back(w);
    return v.length() as int;
}
