// generic_inference_target_conflict — argument evidence (int) wins over the assignment
// target (String) for U, and the mismatch is reported as a conversion at the assignment.
unit generic_inference_target_conflict;

use std.option;

int main() {
    Option<int> f = Some(1);
    Option<String> bad = (move f).and_then(lambda (int x) => Some(x + 1));
    return 0;
}
