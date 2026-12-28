int triple(int x) {
    return x * 3;
}

int main() {
    delegate (int) => int a = triple;
    delegate (int) => int b = triple;
    delegate (int) => int n = null;
    int same = if a == b { 1 } else { 0 };
    int different = if a != n { 1 } else { 0 };
    return same + different - 2;
}
