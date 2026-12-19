
use pkg.mid;

// `x` is declared in pkg.mid and is not exported to this unit.
int main() { return x.leaf(); }
