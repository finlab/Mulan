unit issue260_enum_guard_missing;

enum E { A, B }

int main() {
    E e = E.B;
    bool cond = true;
    int r = match e {
        E.A if cond: 1;
    };
    return r;
}
