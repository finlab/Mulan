unit union_hook_dtor_param;
nocopy nomove struct H { int* p; H() { p = null; } ~H() { } }
union U { H h; int i; }
int take(U u) { return 0; }
int main() { U a = {}; return take(a); }
