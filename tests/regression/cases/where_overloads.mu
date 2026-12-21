unit where_overloads;

use cstd.stdio;

interface IA { int a() const; }
interface IB { int b() const; }
struct SA : IA { public int a() const { return 10; } }
struct SB : IB { public int b() const { return 20; } }

// Generic type overloads: same name, arity, declaration kind; first matching in source order.
struct Box<T> where T: IA {
    T value;
    int which() const { return 1; }
}
struct Box<T> where T: IB {
    T value;
    int which() const { return 2; }
}

// Self-reference resolves to the enclosing overload.
struct Node<T> where T: IA {
    T value;
    Node<T>* next;
}
struct Node<T> where T: IB {
    T value;
    Node<T>* next;
}

// Generic function overloads: fallback declared first still loses to a constrained match.
int classify<T>(T value) { return 0; }
int classify<T>(T value) where T: is_value(T) { return 1; }
int classify<T>(T value) where T: is_reference(T) { return 2; }

// Generic method overloads by method type parameter constraints.
struct Holder {
    int pick<U>(U value) where U: is_value(U) { return 3; }
    int pick<U>(U value) where U: is_reference(U) { return 4; }
}

// Outer type-parameter `where` overloads on methods.
class Wrapper<T> {
public:
    T value;
    Wrapper(T v) { value = v; }
    int outer_kind() const where T: is_value(T) { return 5; }
    int outer_kind() const where T: is_reference(T) { return 6; }
}

// `where` on a type alias, union, variant, and interface method.
type Pair<T> where T: is_value(T) = T;
union Bits<T> where T: is_value(T) { T value; }
variant Choice<T> where T: is_value(T) { Some T; None; }
interface IMake<T> where T: is_value(T) {
    T make();
}

class Widget { public int v; Widget(int x) { v = x; } }
struct IntMaker : IMake<int> { public int make() { return 7; } }

int main() {
    SA sa = {};
    SB sb = {};
    Box<SA> ba = {sa};
    Box<SB> bb = {sb};
    if ba.which() != 1 or bb.which() != 2 { return 1; }
    Node<SA> na = {sa, null};
    Node<SB> nb = {sb, null};
    if na.next != null or nb.next != null { return 2; }
    Widget w = new Widget(1);
    Holder h = {};
    Wrapper<int> wi = Wrapper<int>(1);
    Wrapper<Widget> ww = Wrapper<Widget>(w);
    int total = ba.which() + bb.which() + classify(1) + classify(w) + h.pick(2) +
                h.pick(w) + wi.outer_kind() + ww.outer_kind();
    if total != 1 + 2 + 1 + 2 + 3 + 4 + 5 + 6 { return 3; }
    Pair<int> p = 8;
    Bits<int> bits = {9};
    Choice<int> ch = Choice<int>.Some(10);
    IntMaker maker = {};
    int chosen = 0;
    match move ch {
        Some(v): { chosen = v; }
        None: { return 5; }
    }
    int sum = p + bits.value + chosen + maker.make();
    if sum != 34 { return 4; }
    // SAFETY: test driver writes only through C stdio.
    unsafe { puts(c"where overloads ok"); }
    return 0;
}
