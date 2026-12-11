unit packed_hook_struct;
nocopy nomove struct H { int* p; H() { p = null; } ~H() { } }
packed struct P { H h; int x; }
int main() { return 0; }
