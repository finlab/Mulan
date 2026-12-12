// isize -> int narrows: not implicit (R1).
unit isize_to_int;

int main() {
    isize a = 5;
    int b = a;
    return b;
}
