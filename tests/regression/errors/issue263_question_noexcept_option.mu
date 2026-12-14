unit issue263_question_noexcept_option;

Option<int> f(Option<int> o) noexcept {
    return Some(o? + 1);
}

int main() {
    return 0;
}
