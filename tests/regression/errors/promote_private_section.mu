unit promote_private_section;

use cstd.stdio;

struct Inner { int v; int get() const { return v; } }
struct W {
    Inner inner;
    private:
    promote inner;
}
int main() { return 0; }