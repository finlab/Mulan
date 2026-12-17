unit main;

use liba.defs;
use liba.ext;

int takes<T: IShow>(T x) {
    return 0;
}

int main() {
    S s = {};
    return takes<S>(s);
}
