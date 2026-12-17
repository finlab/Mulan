unit main;

use liba.defs;
use libc.wrap;

int takes<T: IShow>(T x) {
    return 0;
}

int main() {
    S s = {};
    return takes<S>(s);
}
