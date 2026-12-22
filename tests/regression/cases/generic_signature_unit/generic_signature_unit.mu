// generic_signature_unit — generic class method signatures resolve in the declaring
// unit's imports, not in the unit that instantiates the generic type. The entry unit
// only imports libb.holder, not liba.defs where Toy<T> is declared.
unit generic_signature_unit;

use cstd.stdio;
use libb.holder;

int main() {
    // SAFETY: the regression driver writes to stdout through C stdio.
    unsafe {
        Holder<int> h = new Holder<int>(7);
        auto toy = h.make_toy(5, 9);
        if h.read_toy(toy) != 9 { puts(c"generic signature unit fail"); return 1; }
        if h.pick(toy) != 9 { puts(c"generic signature unit pick fail"); return 4; }
        if h.get() != 7 { return 2; }
        if toy.value != 5 { return 3; }
        puts(c"generic signature unit ok");
    }
    return 0;
}
