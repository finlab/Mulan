unit batch_enum_self_ref_384;
enum A { X = 1, Y = X + 1, Z = A.X + 2 }
int main() { if A.Y != 2 { return 1; } if A.Z != 3 { return 2; } return 0; }
