unit const_strip_array_safe;
int main() { int[] a = new int[3]; const int[] v = a; int[] w = v as int[]; return 0; }
