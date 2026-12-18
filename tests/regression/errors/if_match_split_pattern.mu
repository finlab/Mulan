variant V { A; B; }
int main() {
    V v = V.A;
    return match v {
#if true { A }
#else { B }
: 1;
    };
}
