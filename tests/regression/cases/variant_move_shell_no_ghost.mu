unit variant_move_shell_no_ghost;

use cstd.stdio;

unsafe int seq = 0;
unsafe int ctors = 0;
unsafe int dtors = 0;
unsafe int ghosts = 0;

struct Track {
    int id;

    Track(int v) {
        // SAFETY: test counters.
        unsafe { seq += 1; id = seq; ctors += 1; }
    }

    Track(const ref Track o) {
        // SAFETY: test counters.
        unsafe { seq += 1; id = seq; ctors += 1; }
    }

    Track(move Track o) {
        // SAFETY: test counters.
        unsafe { seq += 1; id = seq; ctors += 1; }
        o.id = -999;
    }

    void operator=(const ref Track o) { id = o.id; }
    void operator=(move Track o) { id = o.id; o.id = -999; }

    ~Track() {
        // SAFETY: test counters.
        unsafe {
            dtors += 1;
            if id == 0 { ghosts += 1; }
        }
    }
}

int main() {
    {
        Result<Track, int> r = Ok(Track(1));
        Track x = (move r).unwrap();
        if x.id == 0 { return 1; }
    }
    // SAFETY: test counters.
    unsafe {
        if ctors != dtors { return 2; }
        if ghosts != 0 { return 3; }
        puts(c"variant move shell no ghost ok");
    }
    return 0;
}
