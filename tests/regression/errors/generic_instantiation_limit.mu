unit generic_instantiation_limit;
struct Left<T> { T v; }
struct Right<T> { T v; }
struct Node<T> { Node<Left<T>>* l; Node<Right<T>>* r; }
int main() { Node<int>* p = null; return 0; }
