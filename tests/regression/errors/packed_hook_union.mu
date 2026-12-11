unit packed_hook_union;
nocopy nomove struct H { int* p; H() { p = null; } ~H() { } }
packed union P { H h; int x; }
int main() { return 0; }
