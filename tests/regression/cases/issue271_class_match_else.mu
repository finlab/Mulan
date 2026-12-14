unit issue271_class_match_else;

class C {
public:
    int v;
    C(int x) { v = x; }
}

int f(C c) {
    return match c {
        C obj: obj.v;
        else: 0;
    };
}

int main() {
    C c = new C(9);
    if f(c) != 9 { return 1; }
    if f(null) != 0 { return 2; }
    return 0;
}
