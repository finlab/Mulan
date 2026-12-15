unit struct_named_agg_missing;
struct S { int x; int y; }
int main() { S s = S(x = 1); return 0; }
