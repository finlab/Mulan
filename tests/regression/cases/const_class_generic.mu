unit const_class_generic;

const class Box<T> : Exception {
private:
    T value;

public:
    Box(T v) { value = v; }

    T get() const { return value; }
}

bool check<T>() where T: is_const(T) { return true; }

int main() {
    if not check<Box<int>>() { return 1; }
    try {
        throw new Box<int>(7);
    } catch (Box<int> e) {
        return e.get() - 7;
    }
    return 2;
}
