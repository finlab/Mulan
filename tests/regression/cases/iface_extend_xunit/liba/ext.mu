public unit;

use liba.defs;

// Public interface extension: visible only to units that directly `use liba.ext`.
public extend IShow {
    int extra() const {
        return this.show() + 1;
    }
}
