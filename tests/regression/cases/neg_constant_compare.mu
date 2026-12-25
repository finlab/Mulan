unit neg_constant_compare;

enum IntE : int { Neg = -1, Neg3 = -3 }

int main() {
    int a = IntE.Neg as int;
    if a != -1 { return 1; }
    int b = IntE.Neg3 as int;
    if b != -3 { return 2; }
    int[2] d = [-2..0];
    if d[1] != -1 { return 3; }
    String s = f"{(IntE.Neg as int):x}";
    if s != "ffffffff" { return 4; }
    return 0;
}
