unit const_strip_void_safe;
int main() { int x = 1; const int* p = &x; void* q = p as void*; return 0; }
