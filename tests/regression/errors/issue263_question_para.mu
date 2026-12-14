unit issue263_question_para;

Option<int> f(Option<int> o) {
    para {
        {
            int x = o? + 1;
            x += 1;
        }
    }
    return None;
}

int main() {
    return 0;
}
