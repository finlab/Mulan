public unit;

use liba.defs;
use liba.extint;

int takes_internal<T>(T x) where T: IShow {
    return x.show();
}

public int check_internal() {
    S s = {};
    s.v = 4;
    return takes_internal<S>(s);
}
