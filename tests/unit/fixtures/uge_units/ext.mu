public unit;

use lib;

extend Holder<T> {
    int answer() const {
        return 42;
    }

    U id<U>(U x) const {
        return x;
    }
}
