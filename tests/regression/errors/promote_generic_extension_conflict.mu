unit promote_generic_extension_conflict;

use cstd.stdio;

struct Inner { int v; int get() const { return v; } }
struct G<T> { T value; promote value; }
struct Host { G<Inner> g; }
extend G<T> { int get() const { return 91; } }
int main() { return 0; }