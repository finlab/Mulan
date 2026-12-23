unit debug_enum;

enum E : int { A = 0, B = 200 }

int main() {
    E e = E.B;
    if e == E.B { return 0; }
    return 1;
}
