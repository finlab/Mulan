public unit;

use liba.defs;

public class Holder<T> {
private:
    T item;

public:
    public Holder(T value) {
        item = value;
    }

    public T get() const { return item; }

    public Toy<T> make_toy(T value, int mark) const {
        return Toy<T>(value, mark);
    }

    public int read_toy(const ref Toy<T> toy) const { return toy.mark; }

    // Same-name `where` overloads force the duplicate check to compare signatures across
    // the declaring unit's imports (a generic type here) as well.
    public int pick(const ref Toy<T> toy) const where T: is_value(T) { return toy.mark; }
    public int pick(const ref Toy<T> toy) const where T: is_reference(T) { return toy.mark + 1; }
}
