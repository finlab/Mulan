struct Box<T> {
    T value;

    T get() const {
        return this.value;
    }
}

int main() {
    Box<int> b = {7};
    return b.get() - 7;
}
