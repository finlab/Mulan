unit const_strip_ptr_safe;
int main() { int x = 1; const int* p = &x; int* q = p as int*; return 0; }
