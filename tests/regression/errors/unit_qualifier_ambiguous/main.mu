
use a.b;
use x.a.b;

// Strict suffix matching: `a.b` also matches the longer unit `x.a.b`.
int main() { return a.b.one(); }
