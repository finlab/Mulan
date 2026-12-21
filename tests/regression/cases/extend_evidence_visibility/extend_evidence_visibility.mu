unit extend_evidence_visibility;

use cstd.stdio;
use liba.defs;
use liba.extpub;
use liba.consumer;

int takes<T>(T x) where T: IShow {
    return x.show();
}

int main() {
    // SAFETY: the regression driver writes to stdout through C stdio.
    unsafe {
        S s = {};
        s.v = 3;
        if takes<S>(s) != 3 { puts(c"public evidence"); return 1; }
        C c = new C(5);
        dynamic IShow d = c;
        if d.show() != 5 { puts(c"dynamic evidence"); return 2; }
        if check_internal() != 4 { puts(c"internal evidence"); return 3; }
        puts(c"extend evidence visibility ok");
    }
    return 0;
}
