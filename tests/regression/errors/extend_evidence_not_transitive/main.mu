unit main;

use liba.defs;
use libc.wrap;

int takes<T>(T x) where T: IShow {
    return 0;
}

int main() {
    S s = {};
    return takes<S>(s);
}
