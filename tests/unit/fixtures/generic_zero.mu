struct S {
    int v;
}

class C {
    int v;

    C(int x) { v = x; }
}

T zero<T>() {
    return T();
}

int main() {
    int i = zero<int>();
    S s = zero<S>();
    C c = null;
    if c != null { return 3; }
    return i + s.v;
}