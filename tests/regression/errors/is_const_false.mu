unit is_const_false;

class P { P() { } }

bool check<T>() where T: is_const(T) { return true; }

int main() {
    if not check<P>() { return 1; }
    return 0;
}
