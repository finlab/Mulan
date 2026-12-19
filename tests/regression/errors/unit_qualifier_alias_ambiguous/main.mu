
use a.b as q;
use x.q;

// The alias `q` and the imported unit `x.q` both match the written qualifier.
int main() { return q.one(); }
