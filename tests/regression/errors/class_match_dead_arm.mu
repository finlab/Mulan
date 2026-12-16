unit class_match_dead_arm;
class C { public int v; C(int x) { v = x; } }
int f(C c) {
    return match c {
        C a: 1;
        C b: 2;
        null: 3;
    };
}
int main() { return f(new C(1)); }
