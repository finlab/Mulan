int main() {
    int x =
#if true { 1 }
#else { 2 }
    ;
    return x - 1;
}
