unit local_ref_const;

int main() {
    const int a = 1;
    ref int r = a;
    return r;
}
