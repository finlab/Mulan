struct Box {
    int v;
}

int main() {
    Box[3] arr = [{1}, {2}, {3}];
    int i = 0;
    Box moved = move arr[i];
    return moved.v - 1;
}
