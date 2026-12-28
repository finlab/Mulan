int triple(int x) {
    return x * 3;
}

int main() {
    delegate (int) => int d = triple;
    delegate (int) => int n = null;
    int ok = if d != null { 1 } else { 0 };
    int empty = if n == null { 1 } else { 0 };
    return ok + empty - 2;
}
