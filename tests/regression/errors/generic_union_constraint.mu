unit generic_union_constraint;
interface Tag { int tag() const; }
union Slot<T: Tag> { T value; }
int main() { Slot<int> s = {}; return 0; }
