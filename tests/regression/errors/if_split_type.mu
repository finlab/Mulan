struct S {
#if true { int }
#else { long }
x;
}
int main() { return 0; }
