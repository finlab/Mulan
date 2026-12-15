unit elements_ref_arg;
void bump(ref int x) { x = x + 1; }
int main() { int[2] a = [1, 2]; Elements<int> e = a; bump(e[0]); return 0; }
