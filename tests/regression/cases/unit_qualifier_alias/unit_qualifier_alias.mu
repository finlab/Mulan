unit unit_qualifier_alias;

use pkg.alpha.util as u, pkg.alpha.wrap as w;
use cstd.stdio;

#assert u.LIMIT == 7
#assert util.LIMIT == 7
#assert alpha.util.LIMIT == 7
#assert pkg.alpha.util.LIMIT == 7
#assert u.LIMIT == pkg.alpha.util.LIMIT
#assert sizeof(u.Point) == 8
#assert sizeof(util.Point) == 8
#assert sizeof(pkg.alpha.util.Point) == 8
#assert w.WRAP_VALUE == 5

int main() {
    if add(1, 2) != 3 { return 1; }
    if u.add(1, 2) != 3 { return 2; }
    if util.add(1, 2) != 3 { return 3; }
    if alpha.util.add(1, 2) != 3 { return 4; }
    if pkg.alpha.util.add(1, 2) != 3 { return 5; }
    if u.LIMIT != 7 or util.LIMIT != 7 { return 6; }
    u.Point p = u.Point(3, 4);
    if p.x != 3 or p.y != 4 { return 7; }
    alpha.util.Point q = Point(1, 2);
    if q.x != 1 or q.y != 2 { return 8; }
    if sizeof(u.Point) as int != 8 or sizeof(util.Point) as int != 8 { return 9; }
    u.Box<int> b = Box<int>(9);
    if b.value != 9 { return 10; }
    if w.wrapped_alias() != 42 { return 11; }
    if w.wrapped_suffix() != 42 { return 12; }
    if w.relative_add(2, 3) != 5 { return 13; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"unit qualifier alias ok"); }
    return 0;
}
