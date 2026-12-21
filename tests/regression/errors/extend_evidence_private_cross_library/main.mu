unit main;

use liba.defs;
use liba.ext;

int takes<T>(T x) where T: IShow {
    return 0;
}

int main() {
    S s = {};
    return takes<S>(s);
}
