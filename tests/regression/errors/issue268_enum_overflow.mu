unit issue268_enum_overflow;

enum E { A = 1 << 70 }

int main() {
    return E.A;
}
