unit overload_enum_member;

enum E { A, B }

int f(E e) { return 1; }
int f(int i) { return 2; }
int g(E e) { return 1; }
int g(long i) { return 2; }
int h(E e) { return 1; }
int h(uint i) { return 2; }

int main() {
    if f(E.A) != 1 { return 1; }
    if g(E.A) != 1 { return 2; }
    if h(E.A) != 1 { return 3; }
    if f(3) != 2 { return 4; }
    if g(3) != 2 { return 5; }
    if h(3) != 2 { return 6; }
    return 0;
}
