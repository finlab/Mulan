unit local_ref_conflict;

int main() {
    int a = 1;
    ref int r = a;
    ref int q = a;
    return r + q;
}
