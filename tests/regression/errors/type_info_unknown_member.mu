unit type_info_unknown_member;

int main() {
    type_info t = typeof(int);
    return t.fields();
}
