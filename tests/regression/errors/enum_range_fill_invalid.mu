unit enum_range_fill_invalid;
enum Color { Red = 1, Green = 3 }
int main() {
    Color[2] c = [Color.Red..Color.Green];
    return 0;
}
