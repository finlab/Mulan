unit issue271_class_match_no_null;

class C {
public:
    int v;
    C(int x) { v = x; }
}

int main() {
    C c = null;
    int r = match c {
        C obj: obj.v;
    };
    return r;
}
