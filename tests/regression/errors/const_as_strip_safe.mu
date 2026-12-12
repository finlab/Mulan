unit const_as_strip_safe;

class C {
public:
    int v;
    C(int x) { v = x; }
}

int main() {
    C c = new C(5);
    const C view = c;
    C raw = view as C;
    return raw.v;
}
