unit issue263_question_noexcept_result;

Result<int, int> f(Result<int, int> r) noexcept {
    return Ok(r? + 1);
}

int main() {
    return 0;
}
