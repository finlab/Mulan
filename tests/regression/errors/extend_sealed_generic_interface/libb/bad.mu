public unit;

use liba.gsealed;

public class BadG : SI<int> {
    public int v;
    public BadG() { v = 1; }
    public int get() const { return v; }
}
