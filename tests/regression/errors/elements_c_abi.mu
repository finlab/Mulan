unit elements_c_abi;
extern void f(Elements<int> e);
export void g(Elements<int> e) noexcept { }
int main() { return 0; }
