// Enum members are constants; assigning to one is a const assignment.
unit enum_const_assign;

enum Color { Red, Green }

int main() {
    Color.Red = Color.Green;
    return 0;
}
