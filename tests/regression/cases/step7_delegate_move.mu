unit step7_delegate_move;

class C {
public:
    int v;
    C(int x) { v = x; }
    ~C() { }
}

type F = delegate (C) => int;

int main() {
    F f = lambda (C x) => x.v;
    int result = 0;
    {
        C c = new C(7);
        result = f(move c);
    }
    if result != 7 { return 1; }
    return 0;
}
