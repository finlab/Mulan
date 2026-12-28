unit type_arg_void_result_bare;

int main() {
    Result<void, int> r = Err(1);
    return 0;
}
