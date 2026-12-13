unit shared_public_field_not_sendable;

class Plain {
public:
    int x;
}

shared class Holder {
public:
    const Plain p;
}

int main() {
    return 0;
}
