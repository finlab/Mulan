unit generic_type_overload_duplicate;

interface A { int a(); }
interface B { int b(); }

struct Box<T> where T: A { T value; }
struct Box<T> where T: B { T value; }
struct Box<T> where T: B { T value; }

int main() { return 0; }
