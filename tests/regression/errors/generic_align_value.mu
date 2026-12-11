// align(N) is checked per generic instance, not at the declaration.
unit generic_align_value;

align(N) struct Bad<N: isize> {
    int v;
}

int main() {
    Bad<3> b = {};
    return b.v;
}
