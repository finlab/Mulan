unit generic_type_overload_duplicate;

struct Box<T> where T: copyable(T) { T value; }
struct Box<T> where T: copyable(T) { T value; }

int main() { return 0; }
