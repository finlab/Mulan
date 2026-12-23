unit dynamic_where_default;

// Calling a where-overloaded interface default method through a dynamic interface value
// resolves the ordered group from the interface instance's type arguments.
use cstd.stdio;

class W {
public:
    int v;
    W(int x) { v = x; }
}

interface IShow<T> {
    int kind() where T: is_value(T) { return 1; }
    int kind() where T: is_reference(T) { return 2; }
}

struct ValImpl : IShow<int> { }
class RefImpl : IShow<int> { }
class WImpl : IShow<W> { }

int main() {
    ValImpl v = ValImpl();
    RefImpl r = new RefImpl();
    WImpl w = new WImpl();
    int a = v.kind();
    int b = r.kind();
    dynamic IShow<int> di = r;
    dynamic IShow<W> dw = w;
    int c = di.kind();
    int e = dw.kind();
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"a=%d b=%d c=%d e=%d\n", a, b, c, e); }
    return 0;
}
