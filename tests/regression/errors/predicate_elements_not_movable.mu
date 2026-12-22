unit predicate_elements_not_movable;

void need_movable<T>() where T: movable(T) { }

int main() {
    need_movable<Elements<int>>();
    return 0;
}
