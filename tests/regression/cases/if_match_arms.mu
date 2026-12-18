variant V { A; B; C; }
int main() {
    V v = V.A;
    int r = match v {
        A: 1;
#if true {
        B: 2;
}
#else {
        C: 3;
}
        else: 4;
    };
    if r != 1 { return 1; }
    int s = match v {
#if true {
        A: { 10 }
        B: { 20 }
}
        else: { 30 }
    };
    if s != 10 { return 2; }
    return 0;
}
