unit para_capture_class_not_sendable;
class C { public const int id; public C(int x) : id(x) { } }
int main() {
    C c = new C(1);
    para { { int x = c.id; } }
    return 0;
}
