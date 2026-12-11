unit union_read_for;
union U { bool[4] bs; int i; }
int main() {
    U u = {};
    int n = 0;
    for b in u.bs { if b { n += 1; } }
    return n;
}
