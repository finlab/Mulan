unit issue268_enum_const_expr;

const int K = 7;

enum A { X = 1 + 1 }
enum B { Y = 2 * 3 }
enum C { Z = 1 << 4 }
enum D { W = K }
enum E { N = -3, M = -3 + 1 }

struct Pair { int a; int b; }
enum F { Size = sizeof(Pair), Ref = A.X + B.Y, Nested = (A.X + 1) * 2 }
enum G : byte { Cap = sizeof(Pair) + A.X }

int main() {
    if (A.X as int) != 2 { return 1; }
    if (B.Y as int) != 6 { return 2; }
    if (C.Z as int) != 16 { return 3; }
    if (D.W as int) != 7 { return 4; }
    if (E.N as int) != -3 { return 5; }
    if (E.M as int) != -2 { return 6; }
    if (F.Size as int) != 8 { return 7; }
    if (F.Ref as int) != 8 { return 8; }
    if (F.Nested as int) != 6 { return 9; }
    if (G.Cap as byte) != 10 { return 10; }
    return 0;
}
