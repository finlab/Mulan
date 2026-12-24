unit legacy_exception_names_removed;

int f_index() { throw new IndexError(); }
int f_key() { throw new KeyError(); }
int f_null() { throw new NullReferenceError(); }
int f_cast() { throw new TypeCastError(); }
int f_borrow() { throw new BorrowConflictError(); }
int f_invalid() { throw new InvalidOperationError(); }
int f_arithmetic() { throw new ArithmeticError(); }
int f_oom() { throw new OutOfMemoryError(); }
int f_thread() { throw new ThreadStartError(); }
int f_assert() { throw new AssertionError(); }
int f_datetime() { throw new DateTimeError(); }
int f_random() { throw new RandomError(); }
int f_task() { throw new TaskLimitError(); }
int f_weak_legacy() { throw new WeakExpiredError(); }
int f_weak_removed() { throw new WeakExpiredException(); }

int main() { return 0; }
