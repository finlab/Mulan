unit step7_private_default_ctor;

struct Secret {
    private:
    Secret() { v = 42; }
    public:
    int v;
}

int main() {
    Secret[2] arr = [];
    return 0;
}
