unit union_hook_dtor_return;
nocopy nomove struct H { int* p; H() { p = null; } ~H() { } }
union U { H h; int i; }
U make() { U u = {}; return u; }
int main() { return 0; }
