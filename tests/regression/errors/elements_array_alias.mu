unit elements_array_alias;
type Arr = Elements<int>[2];
int main() { int[2] a = [1, 2]; Elements<int> e = a; Arr arr = [e, e]; return 0; }
