interface I { int f(); }
struct S :
#if true { I }
#else { }
{ int f() { return 1; } }
int main() { return 0; }
