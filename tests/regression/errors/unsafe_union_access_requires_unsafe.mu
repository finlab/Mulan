unit unsafe_union_access_requires_unsafe;

unsafe union U {
    char[] owner;
}

int main() {
    U u = {};
    u.owner = null;
    return 0;
}
