int main() {
    int x = 1;
    return match x {
        1:
#if true { 1; }
#else { 2; }
        else: 3;
    };
}
