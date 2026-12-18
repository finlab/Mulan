int main() {
    int x = 1;
    return match x {
        1: 1;
#if true { }
        else: 2;
    };
}
