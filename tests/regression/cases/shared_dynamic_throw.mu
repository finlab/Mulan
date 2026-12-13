unit shared_dynamic_throw;

use cstd.stdio;

shared class E : Error {
private:
    int n;
public:
    E(int x) { n = x; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        dynamic Error e = new E(1);
        try {
            throw e;
        } catch (TypeCastError err) {
            puts(c"shared dynamic throw rejected");
        }
    }
    return 0;
}
