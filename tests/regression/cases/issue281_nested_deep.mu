unit issue281_nested_deep;

variant L3 {
    Z int;
    W;
}

variant L2 {
    Y L3;
    V;
}

variant L1 {
    X L2;
    U;
}

int f(L1 v) {
    return match v {
        L1.X(L2.Y(L3.Z(n))): n;
        L1.X(L2.Y(L3.W)): 0;
        L1.X(L2.V): 1;
        L1.U: 2;
    };
}

int main() {
    if f(L1.X(L2.Y(L3.Z(7)))) != 7 { return 1; }
    if f(L1.X(L2.V)) != 1 { return 2; }
    if f(L1.U) != 2 { return 3; }
    return 0;
}
