unit issue271_class_match_null;

class C {
public:
    int v;
    C(int x) { v = x; }
}

int f(C c) {
    return match c {
        C obj: obj.v;
        null: 0;
    };
}

int main() {
    C c = new C(7);
    if f(c) != 7 { return 1; }
    if f(null) != 0 { return 2; }
    return 0;
}
