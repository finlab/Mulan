interface Action {
    int run();
}

class Job : Action {
    int value;

    Job(int v) {
        this.value = v;
    }

    int run() {
        return this.value;
    }
}

int run_job<T>(T job) where T: is_class(T) & Action {
    return job.run();
}

int double_it<T>(T x) where T: is_value(T) {
    return x * 2;
}

int main() {
    Job job = new Job(5);
    return run_job(job) - 5 + double_it(4) - 8;
}
