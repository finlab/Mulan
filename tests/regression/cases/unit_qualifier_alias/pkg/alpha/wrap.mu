public unit;

use pkg.alpha.util as u;
use .util as rel;

#assert u.LIMIT == 7
#assert rel.LIMIT == 7
#assert sizeof(u.Point) == 8
#assert sizeof(rel.Point) == 8

public const int WRAP_VALUE = 5;

public int wrapped_alias() { return u.secret(); }

public int wrapped_suffix() { return alpha.util.secret(); }

public int relative_add(int a, int b) { return rel.add(a, b); }
