unit issue717_sizeof_user_types;
struct S { public int a; }
type Alias = int;
int main() {
    if sizeof(S*) != sizeof(int*) { return 1; }
    if sizeof(S[4]) != 4 * sizeof(S) { return 2; }
    if sizeof(Alias*) != sizeof(int*) { return 3; }
    if sizeof(Alias[2]) != 2 * sizeof(int) { return 4; }
    type_info t = typeof(S*);
    type_info u = typeof(S[4]);
    type_info v = typeof(Alias*);
    type_info w = typeof(Alias[2]);
    if t.size() != sizeof(S*) { return 5; }
    if u.size() != sizeof(S[4]) { return 6; }
    if v.size() != sizeof(Alias*) { return 7; }
    if w.size() != sizeof(Alias[2]) { return 8; }
    return 0;
}
