unit match_arm_void_call;

variant V { A int; B int; }
void nothing() { }

int main() {
    V v = V.A(1);
    int r = match v {
        V.A(n): { nothing(); }
        V.B(n): { n }
    };
    return r;
}
