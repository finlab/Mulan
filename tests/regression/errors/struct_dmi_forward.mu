struct S { const int b = a + 1; const int a = 1; }
int main() { S s = {}; return s.b; }
