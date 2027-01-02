unit issue723_724_xunit;
use u3;
use u5;
enum E : u5.UB { A, Bb }
#if sizeof(E) == 1 { const int OK = 1; }
int main() {
    u3.PS p = u3.PS(x = 1, y = 2);
    if p.x != 1 or p.y != 2 { return 1; }
    u3.PU u = u3.PU(a = 3);
    if u.a != 3 { return 2; }
    if sizeof(E) != 1 { return 3; }
    if OK != 1 { return 4; }
    return 0;
}
