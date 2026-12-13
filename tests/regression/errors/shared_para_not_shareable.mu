unit shared_para_not_shareable;

shared class Bad {
private:
    int n;
public:
    void inc() { n += 1; }
}

int main() {
    Bad b = new Bad();
    para {
        { b.inc(); }
    }
    return 0;
}
