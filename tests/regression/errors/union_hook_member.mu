unit union_hook_member;
nocopy nomove struct H { int* p; H() { p = null; } ~H() { } }
union U { H h; int i; }
int main() { return 0; }
