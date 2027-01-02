unit issue710_generic_default_arg;
int f<T>(int n = sizeof(T)) { return n; }
int main() { return f<int>(); }
