// generic_lambda_unbound — a lambda returning None gives no evidence for the result
// type argument U, and there is no enclosing expected type; report one inference failure.
unit generic_lambda_unbound;

use std.option;

int main() {
    Option<int> f = Some(1);
    auto g = (move f).and_then(lambda (int x) => None);
    return 0;
}
