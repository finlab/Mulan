unit generic_sibling_bound_param;

interface IIter<U> { U at(int i); }
struct It : IIter<int> { int at(int i) { return i; } }

U first<T, U>(T it) where T: IIter<U> { return it.at(7); }

int main() {
    It i = It();
    return first(i) - 7;
}
