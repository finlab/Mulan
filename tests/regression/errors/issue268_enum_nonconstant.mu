unit issue268_enum_nonconstant;

int f() { return 1; }

enum E { A = f() }

int main() {
    return E.A;
}
