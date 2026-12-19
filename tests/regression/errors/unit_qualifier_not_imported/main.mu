
use pkg.mid;

// `pkg.leaf` is loaded transitively through pkg.mid but is not directly imported here.
int main() { return pkg.leaf.leaf(); }
