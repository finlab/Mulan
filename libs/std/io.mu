// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.mem;
use std.cursors;
use std.comptime;
use cstd.errno;

// The blocking offload path needs the task runtime, which only exists on x86_64
// Windows/Linux; other targets call the blocking primitives directly.
#if not is_single_threaded and target_arch == TargetArch.X86_64 and target_os != TargetOS.MacOS {
    use std.fiber;
    use std.atomic;
}

// std.io — byte-stream protocols, IoError, default helpers, buffered wrappers, memory
// streams, and standard streams. See spec/lib_spec/io-api.md.
//
// Everything here moves bytes only: no text mode and no newline translation. `String`
// is UTF-8; text helpers (`read_line`, `write_string`) convert at that boundary.

public const isize DEFAULT_BUFFER_SIZE = 8192;

// ---------------------------------------------------------------------------
// IoError

public enum IoErrorKind {
    UnexpectedEof,
    Interrupted,
    WouldBlock,
    TimedOut,
    NotFound,
    PermissionDenied,
    AlreadyExists,
    InvalidInput,
    InvalidData,
    WriteZero,
    BrokenPipe,
    ConnectionRefused,
    ConnectionReset,
    ConnectionAborted,
    NotConnected,
    AddrInUse,
    AddrNotAvailable,
    Unsupported,
    Canceled,
    Other,
}

public const struct IoError : IFormattable {
    public const IoErrorKind kind;
    public const int raw_code;        // OS errno / Win32 code; 0 when not OS-derived

    public String describe() const {
        String text = "io error";
        match kind {
            IoErrorKind.UnexpectedEof: { text = "unexpected end of file"; }
            IoErrorKind.Interrupted: { text = "operation interrupted"; }
            IoErrorKind.WouldBlock: { text = "operation would block"; }
            IoErrorKind.TimedOut: { text = "operation timed out"; }
            IoErrorKind.NotFound: { text = "not found"; }
            IoErrorKind.PermissionDenied: { text = "permission denied"; }
            IoErrorKind.AlreadyExists: { text = "already exists"; }
            IoErrorKind.InvalidInput: { text = "invalid input"; }
            IoErrorKind.InvalidData: { text = "invalid data"; }
            IoErrorKind.WriteZero: { text = "write made no progress"; }
            IoErrorKind.BrokenPipe: { text = "broken pipe"; }
            IoErrorKind.ConnectionRefused: { text = "connection refused"; }
            IoErrorKind.ConnectionReset: { text = "connection reset"; }
            IoErrorKind.ConnectionAborted: { text = "connection aborted"; }
            IoErrorKind.NotConnected: { text = "not connected"; }
            IoErrorKind.AddrInUse: { text = "address in use"; }
            IoErrorKind.AddrNotAvailable: { text = "address not available"; }
            IoErrorKind.Unsupported: { text = "unsupported operation"; }
            IoErrorKind.Canceled: { text = "operation canceled"; }
            IoErrorKind.Other: { text = "io error"; }
        }
        if raw_code != 0 { return f"{text} (os error {raw_code})"; }
        return text;
    }

    public String to_string() const {
        return this.describe();
    }
}

internal IoError __io_error(IoErrorKind kind) {
    return IoError(kind = kind, raw_code = 0);
}

internal IoError __os_error(IoErrorKind kind, int raw_code) {
    return IoError(kind = kind, raw_code = raw_code);
}

// ---------------------------------------------------------------------------
// Protocols

public interface IReader {
    // Read at most `count` bytes into buffer[offset .. offset+count).
    // Ok(Some(n)) has n > 0 (Some(0) only when count == 0); Ok(None) is EOF.
    Result<Option<isize>, IoError> read(byte[] buffer, isize offset, isize count);

    Result<Void, IoError> read_exact(byte[] buffer, isize offset, isize count) {
        if offset < 0 or count < 0 or offset > buffer.length() or
           count > buffer.length() - offset {
            throw IndexException();
        }
        isize done = 0;
        while done < count {
            match this.read(buffer, offset + done, count - done) {
                Ok(Some(n)): {
                    if n <= 0 or n > count - done { throw InvalidOperationException(); }
                    done += n;
                }
                Ok(None): { return Err(__io_error(IoErrorKind.UnexpectedEof)); }
                Err(e): { return Err(move e); }
            }
        }
        return Ok(Void());
    }

    Result<byte[], IoError> read_all() {
        GrowableBuffer<byte> collected = GrowableBuffer<byte>();
        byte[] chunk = new byte[DEFAULT_BUFFER_SIZE];
        while true {
            match this.read(chunk, 0, chunk.length()) {
                Ok(Some(n)): {
                    if n <= 0 or n > chunk.length() { throw InvalidOperationException(); }
                    // SAFETY: read filled n bytes at chunk[0..n); append_pod copies them.
                    unsafe { collected.append_pod(chunk.ptr(), n); }
                }
                Ok(None): { break; }
                Err(e): { return Err(move e); }
            }
        }
        return Ok((move collected).into_array());
    }
}

public interface IWriter {
    // Write at most `count` bytes; returns how many were accepted (0 <= n <= count).
    Result<isize, IoError> write(const byte[] buffer, isize offset, isize count);

    // Virtual so buffered writers can override it; unbuffered writers need not declare it.
    virtual Result<Void, IoError> flush() {
        return Ok(Void());
    }

    Result<Void, IoError> write_all(const byte[] buffer, isize offset, isize count) {
        if offset < 0 or count < 0 or offset > buffer.length() or
           count > buffer.length() - offset {
            throw IndexException();
        }
        isize done = 0;
        while done < count {
            match this.write(buffer, offset + done, count - done) {
                Ok(n): {
                    if n < 0 or n > count - done { throw InvalidOperationException(); }
                    if n == 0 { return Err(__io_error(IoErrorKind.WriteZero)); }
                    done += n;
                }
                Err(e): { return Err(move e); }
            }
        }
        return Ok(Void());
    }

    Result<Void, IoError> write_string(const String text) {
        const isize len = text.length();
        if len == 0 { return Ok(Void()); }
        byte[] bytes = new byte[len];
        // SAFETY: text stays alive during the copy; __bytes_data is readable for length() bytes.
        unsafe {
            byte* source = text.__bytes_data();
            isize i = 0;
            while i < len { bytes[i] = source[i]; i += 1; }
        }
        return this.write_all(bytes, 0, len);
    }
}

public enum SeekWhence { Start, Current, End }

public interface ISeek {
    // Set the absolute position (relative to the stream start) and return it.
    Result<isize, IoError> seek(isize offset, SeekWhence whence);

    Result<isize, IoError> tell() {
        return this.seek(0, SeekWhence.Current);
    }
}

public interface IBufferedReader : IReader {
    // One line: trailing '\n' and an immediately preceding '\r' are stripped; an empty
    // line is Ok(Some("")); EOF with no data is Ok(None).
    Result<Option<String>, IoError> read_line();
}

internal Result<Option<String>, IoError> __string_from_bytes(byte[] bytes) {
    match String.from_bytes(bytes) {
        Ok(text): { return Ok(Some(move text)); }
        Err(_): { return Err(__io_error(IoErrorKind.InvalidData)); }
    }
    return Err(__io_error(IoErrorKind.InvalidData));
}

// ---------------------------------------------------------------------------
// LinesCursor + lines()

public struct LinesCursor<R> : ICursor<Result<String, IoError>> where R: IBufferedReader {
private:
    R reader;
    bool done;

public:
    public LinesCursor(R reader) {
        this.reader = move reader;
        this.done = false;
    }

    public Option<Result<String, IoError>> next() {
        if this.done { return None; }
        Result<Option<String>, IoError> result = this.reader.read_line();
        match move result {
            Ok(Some(line)): { return Some(Ok(move line)); }
            Ok(None): { this.done = true; return Option<Result<String, IoError>>(); }
            Err(e): { this.done = true; return Some(Err(move e)); }
        }
        return None;
    }
}

public extend IBufferedReader {
    LinesCursor<Self> lines() {
        return LinesCursor<Self>(this);
    }
}

// ---------------------------------------------------------------------------
// Buffered wrappers for sources/sinks that do not buffer themselves.

public class BufferedReader<R> : IReader, IBufferedReader where R: IReader {
private:
    R inner;
    byte[] buffer;
    isize pos;
    isize limit;

public:
    public BufferedReader(R reader) {
        this.inner = move reader;
        this.buffer = new byte[DEFAULT_BUFFER_SIZE];
        this.pos = 0;
        this.limit = 0;
    }

    public BufferedReader(R reader, isize buffer_size) {
        if buffer_size <= 0 { throw InvalidOperationException(); }
        this.inner = move reader;
        this.buffer = new byte[buffer_size];
        this.pos = 0;
        this.limit = 0;
    }

    public static BufferedReader<R> with_capacity(R reader, isize buffer_size) {
        if buffer_size <= 0 { throw InvalidOperationException(); }
        return new BufferedReader<R>(move reader, buffer_size);
    }

    // Hands back the inner reader; unread buffered bytes are discarded and this wrapper
    // must not be used afterwards.
    public R into_inner() {
        this.pos = 0;
        this.limit = 0;
        return this.inner;
    }

    public Result<Option<isize>, IoError> read(byte[] buffer, isize offset, isize count) {
        if offset < 0 or count < 0 or offset > buffer.length() or
           count > buffer.length() - offset {
            throw IndexException();
        }
        if count == 0 { return Ok(Some(0)); }
        if this.pos >= this.limit {
            match this.inner.read(this.buffer, 0, this.buffer.length()) {
                Ok(Some(n)): {
                    if n <= 0 or n > this.buffer.length() { throw InvalidOperationException(); }
                    this.pos = 0;
                    this.limit = n;
                }
                Ok(None): { return Ok(None); }
                Err(e): { return Err(move e); }
            }
        }
        isize available = this.limit - this.pos;
        isize n = count;
        if n > available { n = available; }
        isize i = 0;
        while i < n {
            buffer[offset + i] = this.buffer[this.pos + i];
            i += 1;
        }
        this.pos += n;
        return Ok(Some(n));
    }

    public Result<Option<String>, IoError> read_line() {
        GrowableBuffer<byte> line = GrowableBuffer<byte>();
        while true {
            if this.pos >= this.limit {
                match this.inner.read(this.buffer, 0, this.buffer.length()) {
                    Ok(Some(n)): {
                        if n <= 0 or n > this.buffer.length() {
                            throw InvalidOperationException();
                        }
                        this.pos = 0;
                        this.limit = n;
                    }
                    Ok(None): {
                        if line.length() == 0 { return Ok(Option<String>()); }
                        return __string_from_bytes(line.to_array());
                    }
                    Err(e): { return Err(move e); }
                }
            }
            isize start = this.pos;
            isize i = start;
            while i < this.limit and this.buffer[i] != 10 {
                i += 1;
            }
            if i >= this.limit {
                // No newline in the current buffered window: keep the bytes and refill.
                isize chunk = this.limit - start;
                if chunk > 0 {
                    // SAFETY: start..limit is inside the buffer and holds chunk readable bytes.
                    unsafe { line.append_pod(this.buffer.ptr() + start, chunk); }
                }
                this.pos = this.limit;
                continue;
            }
            isize chunk = i - start;
            if chunk > 0 {
                // SAFETY: start..i is inside the buffer and holds chunk readable bytes.
                unsafe { line.append_pod(this.buffer.ptr() + start, chunk); }
            }
            this.pos = i + 1;
            if line.length() > 0 {
                match line.last() {
                    Some(last): {
                        if last == 13 { line.truncate(line.length() - 1); }
                    }
                    None: { }
                }
            }
            return __string_from_bytes(line.to_array());
        }
        return Ok(Option<String>());
    }
}

public class BufferedWriter<W> : IWriter where W: IWriter {
private:
    W inner;
    byte[] buffer;
    isize used;

public:
    public BufferedWriter(W writer) {
        this.inner = move writer;
        this.buffer = new byte[DEFAULT_BUFFER_SIZE];
        this.used = 0;
    }

    public BufferedWriter(W writer, isize buffer_size) {
        if buffer_size <= 0 { throw InvalidOperationException(); }
        this.inner = move writer;
        this.buffer = new byte[buffer_size];
        this.used = 0;
    }

    public static BufferedWriter<W> with_capacity(W writer, isize buffer_size) {
        if buffer_size <= 0 { throw InvalidOperationException(); }
        return new BufferedWriter<W>(move writer, buffer_size);
    }

    public Result<isize, IoError> write(const byte[] buffer, isize offset, isize count) {
        if offset < 0 or count < 0 or offset > buffer.length() or
           count > buffer.length() - offset {
            throw IndexException();
        }
        if count == 0 { return Ok(0); }
        if this.used == 0 and count >= this.buffer.length() {
            // Large write with an empty buffer: pass straight through.
            return this.inner.write(buffer, offset, count);
        }
        if this.used + count <= this.buffer.length() {
            isize i = 0;
            while i < count {
                this.buffer[this.used + i] = buffer[offset + i];
                i += 1;
            }
            this.used += count;
            return Ok(count);
        }
        match this.flush() {
            Err(e): { return Err(move e); }
            Ok(_): { }
        }
        if count >= this.buffer.length() {
            return this.inner.write(buffer, offset, count);
        }
        isize i = 0;
        while i < count {
            this.buffer[i] = buffer[offset + i];
            i += 1;
        }
        this.used = count;
        return Ok(count);
    }

    public Result<Void, IoError> flush() {
        if this.used == 0 { return Ok(Void()); }
        match this.inner.write_all(this.buffer, 0, this.used) {
            Ok(_): { this.used = 0; return Ok(Void()); }
            Err(e): { return Err(move e); }
        }
        return Ok(Void());
    }

    public ~BufferedWriter() {
        // Best effort: destructor cannot report errors (callers must call flush()).
        if this.used > 0 {
            this.inner.write_all(this.buffer, 0, this.used);
            this.used = 0;
        }
    }
}

// ---------------------------------------------------------------------------
// Memory streams

public class SliceReader : IReader, ISeek {
private:
    byte[] data;
    isize begin;
    isize len;
    isize pos;

public:
    public SliceReader(byte[] data) : data(move data), begin(0), len(0), pos(0) {
        this.len = this.data.length();
    }

    public SliceReader(byte[] data, isize offset, isize length) {
        if offset < 0 or length < 0 or offset > data.length() or
           length > data.length() - offset {
            throw IndexException();
        }
        this.data = move data;
        this.begin = offset;
        this.len = length;
        this.pos = 0;
    }

    public Result<Option<isize>, IoError> read(byte[] buffer, isize offset, isize count) {
        if offset < 0 or count < 0 or offset > buffer.length() or
           count > buffer.length() - offset {
            throw IndexException();
        }
        if count == 0 { return Ok(Some(0)); }
        if this.pos >= this.len { return Ok(None); }
        isize n = this.len - this.pos;
        if n > count { n = count; }
        isize i = 0;
        while i < n {
            buffer[offset + i] = this.data[this.begin + this.pos + i];
            i += 1;
        }
        this.pos += n;
        return Ok(Some(n));
    }

    public Result<isize, IoError> seek(isize offset, SeekWhence whence) {
        isize base = 0;
        match whence {
            SeekWhence.Start: { base = 0; }
            SeekWhence.Current: { base = this.pos; }
            SeekWhence.End: { base = this.len; }
        }
        isize target = base + offset;
        if target < 0 or target > this.len {
            return Err(__io_error(IoErrorKind.InvalidInput));
        }
        this.pos = target;
        return Ok(target);
    }

    public isize length() const { return len; }
}

public class SliceWriter : IWriter, ISeek {
private:
    byte[] data;
    isize pos;

public:
    public SliceWriter(byte[] data) : data(move data), pos(0) { }

    public Result<isize, IoError> write(const byte[] buffer, isize offset, isize count) {
        if offset < 0 or count < 0 or offset > buffer.length() or
           count > buffer.length() - offset {
            throw IndexException();
        }
        if count == 0 { return Ok(0); }
        if this.pos >= this.data.length() { return Ok(0); }
        isize n = this.data.length() - this.pos;
        if n > count { n = count; }
        isize i = 0;
        while i < n {
            this.data[this.pos + i] = buffer[offset + i];
            i += 1;
        }
        this.pos += n;
        return Ok(n);
    }

    public Result<isize, IoError> seek(isize offset, SeekWhence whence) {
        isize base = 0;
        match whence {
            SeekWhence.Start: { base = 0; }
            SeekWhence.Current: { base = this.pos; }
            SeekWhence.End: { base = this.data.length(); }
        }
        isize target = base + offset;
        if target < 0 or target > this.data.length() {
            return Err(__io_error(IoErrorKind.InvalidInput));
        }
        this.pos = target;
        return Ok(target);
    }

    public isize written() const { return pos; }
}

public class GrowableWriter : IWriter {
private:
    GrowableBuffer<byte> buffer;

public:
    public GrowableWriter() {
        this.buffer = GrowableBuffer<byte>();
    }

    public GrowableWriter(isize capacity) {
        if capacity < 0 { throw InvalidOperationException(); }
        this.buffer = GrowableBuffer<byte>(capacity);
    }

    public Result<isize, IoError> write(const byte[] buffer, isize offset, isize count) {
        if offset < 0 or count < 0 or offset > buffer.length() or
           count > buffer.length() - offset {
            throw IndexException();
        }
        if count == 0 { return Ok(0); }
        // SAFETY: offset..offset+count is readable in the source array; append_pod copies.
        unsafe { this.buffer.append_pod(buffer.ptr() + offset, count); }
        return Ok(count);
    }

    public isize length() const { return buffer.length(); }

    // Takes the accumulated bytes; the writer is empty afterwards.
    public byte[] into_bytes() {
        // SAFETY: the buffer is owned by this writer and moved out once.
        unsafe {
            GrowableBuffer<byte> taken = move this.buffer;
            return (move taken).into_array();
        }
    }
}

// ---------------------------------------------------------------------------
// Standard streams

#if target_os == TargetOS.Windows {
    private extern void* GetStdHandle(int which);
    private extern int ReadFile(void* handle, void* buffer, uint count, uint* read_count,
                                void* overlapped);
    private extern int WriteFile(void* handle, const void* buffer, uint count,
                                 uint* written_count, void* overlapped);
    private extern int GetConsoleMode(void* handle, uint* mode);
    private extern uint GetLastError();

    private ulong __std_handle(int which) {
        int id = -10;
        if which == 1 { id = -11; }
        else if which == 2 { id = -12; }
        void* handle = null;
        // SAFETY: GetStdHandle returns the process standard handle (possibly invalid).
        unsafe { handle = GetStdHandle(id); }
        return handle as ulong;
    }

    private bool __std_is_terminal(ulong handle) {
        uint mode = 0u;
        int ok = 0;
        // SAFETY: GetConsoleMode writes one uint through mode for a console handle.
        unsafe { ok = GetConsoleMode(handle as void*, &mode); }
        return ok != 0;
    }

    private IoErrorKind __map_std_error(uint code) {
        if code == 5u { return IoErrorKind.PermissionDenied; }
        if code == 109u or code == 232u { return IoErrorKind.BrokenPipe; }
        if code == 87u or code == 6u { return IoErrorKind.InvalidInput; }
        if code == 50u { return IoErrorKind.Unsupported; }
        if code == 995u { return IoErrorKind.Canceled; }
        if code == 1460u { return IoErrorKind.TimedOut; }
        return IoErrorKind.Other;
    }

    private Result<isize, IoError> __std_read_sync(ulong handle, byte* buffer, isize count) {
        if count <= 0 { return Ok(0); }
        uint got = 0u;
        int ok = 0;
        // SAFETY: buffer points to count writable bytes; handle is a live standard handle.
        unsafe { ok = ReadFile(handle as void*, buffer as void*, count as uint, &got, null); }
        if ok == 0 {
            uint code = 0u;
            // SAFETY: read the calling thread's last error after ReadFile failed.
            unsafe { code = GetLastError(); }
            if code == 38u or code == 109u { return Ok(0); }
            return Err(__os_error(__map_std_error(code), code as int));
        }
        return Ok(got as isize);
    }

    private Result<isize, IoError> __std_write_sync(ulong handle, const byte* buffer,
                                                    isize count) {
        if count <= 0 { return Ok(0); }
        uint wrote = 0u;
        int ok = 0;
        // SAFETY: buffer points to count readable bytes; handle is a live standard handle.
        unsafe { ok = WriteFile(handle as void*, buffer as void*, count as uint, &wrote, null); }
        if ok == 0 {
            uint code = 0u;
            // SAFETY: read the calling thread's last error after WriteFile failed.
            unsafe { code = GetLastError(); }
            return Err(__os_error(__map_std_error(code), code as int));
        }
        return Ok(wrote as isize);
    }
}
#elif target_os == TargetOS.Linux or target_os == TargetOS.MacOS {
    private extern isize read(int fd, void* buffer, usize count);
    private extern isize write(int fd, const void* buffer, usize count);
    private extern int isatty(int fd);

    private ulong __std_handle(int which) {
        return which as ulong;
    }

    private bool __std_is_terminal(ulong handle) {
        int r = 0;
        // SAFETY: isatty accepts any fd; handles 0/1/2 are always open in a normal process.
        unsafe { r = isatty(handle as int); }
        return r != 0;
    }

    private IoErrorKind __map_std_errno(int code) {
        if code == 13 { return IoErrorKind.PermissionDenied; }
        if code == 22 or code == 9 { return IoErrorKind.InvalidInput; }
        if code == 32 { return IoErrorKind.BrokenPipe; }
        if code == 4 { return IoErrorKind.Interrupted; }
        return IoErrorKind.Other;
    }

    private Result<isize, IoError> __std_read_sync(ulong handle, byte* buffer, isize count) {
        if count <= 0 { return Ok(0); }
        isize got = 0;
        // SAFETY: buffer points to count writable bytes; handle is a live fd.
        unsafe { got = read(handle as int, buffer as void*, count as usize); }
        if got < 0 {
            int code = 0;
            // SAFETY: errno_ptr returns the calling thread's errno slot.
            unsafe { code = *errno_ptr(); }
            return Err(__os_error(__map_std_errno(code), code));
        }
        return Ok(got);
    }

    private Result<isize, IoError> __std_write_sync(ulong handle, const byte* buffer,
                                                    isize count) {
        if count <= 0 { return Ok(0); }
        isize wrote = 0;
        // SAFETY: buffer points to count readable bytes; handle is a live fd.
        unsafe { wrote = write(handle as int, buffer as const void*, count as usize); }
        if wrote < 0 {
            int code = 0;
            // SAFETY: errno_ptr returns the calling thread's errno slot.
            unsafe { code = *errno_ptr(); }
            return Err(__os_error(__map_std_errno(code), code));
        }
        return Ok(wrote);
    }
}
#else {
    #error "std.io: no standard-stream backend for this target"
}

#if not is_single_threaded and target_arch == TargetArch.X86_64 and target_os != TargetOS.MacOS {
    private Result<isize, IoError> __std_read(ulong handle, byte* buffer, isize count) {
        Fiber<Result<isize, IoError>> job = blocking<Result<isize, IoError>>(
            lambda [handle, buffer, count] () => {
                return __std_read_sync(handle, buffer, count);
            });
        match job.join() {
            Ok(result): { return result; }
            Err(_): { return Err(__io_error(IoErrorKind.Other)); }
        }
        return Err(__io_error(IoErrorKind.Other));
    }

    private Result<isize, IoError> __std_write(ulong handle, const byte* buffer, isize count) {
        Fiber<Result<isize, IoError>> job = blocking<Result<isize, IoError>>(
            lambda [handle, buffer, count] () => {
                return __std_write_sync(handle, buffer, count);
            });
        match job.join() {
            Ok(result): { return result; }
            Err(_): { return Err(__io_error(IoErrorKind.Other)); }
        }
        return Err(__io_error(IoErrorKind.Other));
    }
}
#else {
    private Result<isize, IoError> __std_read(ulong handle, byte* buffer, isize count) {
        return __std_read_sync(handle, buffer, count);
    }
    private Result<isize, IoError> __std_write(ulong handle, const byte* buffer, isize count) {
        return __std_write_sync(handle, buffer, count);
    }
}

// Direct stdout write used by std.fmt.print/println: bypasses the buffered Stdout object
// and holds no shared mutable state other than the write serialization below.
private Result<Void, IoError> __stdout_write_direct_unlocked(const byte* data, isize count) {
    if count <= 0 { return Ok(Void()); }
    const ulong handle = __std_handle(1);
    isize done = 0;
    while done < count {
        Result<isize, IoError> step = Ok(0);
        // SAFETY: data holds count readable bytes and done < count.
        unsafe { step = __std_write(handle, data + done, count - done); }
        match step {
            Ok(n): {
                if n <= 0 { return Err(__io_error(IoErrorKind.WriteZero)); }
                done += n;
            }
            Err(e): { return Err(move e); }
        }
    }
    return Ok(Void());
}

#if not is_single_threaded and target_arch == TargetArch.X86_64 and target_os != TargetOS.MacOS {
    extern int muc_rt_wait32(void* address, uint expected, long timeout_ns);
    extern void muc_rt_wake32(void* address, int count);

    private unsafe uint __stdout_write_lock_word = 0u;

    private void __stdout_write_acquire(uint* state) {
        while true {
            uint expected = 0u;
            bool acquired = false;
            // SAFETY: state points to a live naturally aligned lock word.
            unsafe {
                acquired = atomic_compare_exchange<uint>(state, expected, 1u,
                                                          MemoryOrder.Acquire,
                                                          MemoryOrder.Relaxed);
            }
            if acquired { return; }
            if expected != 0u {
                // SAFETY: wait on the lock word until the holder publishes the release.
                unsafe {
                    if muc_rt_wait32(state as void*, expected, -1L) != 0 {
                        throw InvalidOperationException();
                    }
                }
            }
        }
    }

    private void __stdout_write_release(uint* state) {
        // SAFETY: state is the lock word held by this call.
        unsafe { atomic_store<uint>(state, 0u, MemoryOrder.Release); }
        // SAFETY: wake one parked writer after the release is published.
        unsafe { muc_rt_wake32(state as void*, 1); }
    }

    internal Result<Void, IoError> __stdout_write_direct(const byte* data, isize count) {
        if count <= 0 { return Ok(Void()); }
        uint* state = null;
        // SAFETY: the lock word is a process-lifetime aligned static.
        unsafe { state = &__stdout_write_lock_word; }
        __stdout_write_acquire(state);
        Result<Void, IoError> result = Ok(Void());
        try {
            result = __stdout_write_direct_unlocked(data, count);
        } catch (Exception error) {
            __stdout_write_release(state);
            throw;
        }
        __stdout_write_release(state);
        return result;
    }
}
#else {
    internal Result<Void, IoError> __stdout_write_direct(const byte* data, isize count) {
        return __stdout_write_direct_unlocked(data, count);
    }
}

public class Stdin : IReader, IBufferedReader {
private:
    ulong handle;
    byte[] buffer;
    isize pos;
    isize limit;

public:
    public Stdin() {
        this.handle = __std_handle(0);
        this.buffer = new byte[DEFAULT_BUFFER_SIZE];
        this.pos = 0;
        this.limit = 0;
    }

    public bool is_terminal() const { return __std_is_terminal(handle); }

    public Result<Option<isize>, IoError> read(byte[] buffer, isize offset, isize count) {
        if offset < 0 or count < 0 or offset > buffer.length() or
           count > buffer.length() - offset {
            throw IndexException();
        }
        if count == 0 { return Ok(Some(0)); }
        if this.pos >= this.limit {
            Result<isize, IoError> got = Ok(0);
            // SAFETY: buffer is live with buffer.length() writable bytes.
            unsafe { got = __std_read(this.handle, this.buffer.ptr(), this.buffer.length()); }
            match got {
                Ok(n): {
                    if n == 0 { return Ok(Option<isize>()); }
                    this.pos = 0;
                    this.limit = n;
                }
                Err(e): { return Err(move e); }
            }
        }
        isize available = this.limit - this.pos;
        isize n = count;
        if n > available { n = available; }
        isize i = 0;
        while i < n {
            buffer[offset + i] = this.buffer[this.pos + i];
            i += 1;
        }
        this.pos += n;
        return Ok(Some(n));
    }

    public Result<Option<String>, IoError> read_line() {
        GrowableBuffer<byte> line = GrowableBuffer<byte>();
        while true {
            if this.pos >= this.limit {
                Result<isize, IoError> got = Ok(0);
                // SAFETY: buffer is live with buffer.length() writable bytes.
                unsafe { got = __std_read(this.handle, this.buffer.ptr(), this.buffer.length()); }
                match got {
                    Ok(n): {
                        if n == 0 {
                            if line.length() == 0 { return Ok(Option<String>()); }
                            return __string_from_bytes(line.to_array());
                        }
                        this.pos = 0;
                        this.limit = n;
                    }
                    Err(e): { return Err(move e); }
                }
            }
            isize start = this.pos;
            isize i = start;
            while i < this.limit and this.buffer[i] != 10 { i += 1; }
            if i >= this.limit {
                isize chunk = this.limit - start;
                if chunk > 0 {
                    // SAFETY: start..limit lies inside buffer and holds chunk readable bytes.
                    unsafe { line.append_pod(this.buffer.ptr() + start, chunk); }
                }
                this.pos = this.limit;
                continue;
            }
            isize chunk = i - start;
            if chunk > 0 {
                // SAFETY: start..i lies inside buffer and holds chunk readable bytes.
                unsafe { line.append_pod(this.buffer.ptr() + start, chunk); }
            }
            this.pos = i + 1;
            if line.length() > 0 {
                match line.last() {
                    Some(last): {
                        if last == 13 { line.truncate(line.length() - 1); }
                    }
                    None: { }
                }
            }
            return __string_from_bytes(line.to_array());
        }
        return Ok(Option<String>());
    }
}

public class Stdout : IWriter {
private:
    ulong handle;
    byte[] buffer;
    isize used;
    bool terminal;
    bool line_mode;

public:
    public Stdout() {
        this.handle = __std_handle(1);
        this.terminal = __std_is_terminal(this.handle);
        this.line_mode = this.terminal;
        this.buffer = new byte[DEFAULT_BUFFER_SIZE];
        this.used = 0;
    }

    public bool is_terminal() const { return terminal; }

    public Result<isize, IoError> write(const byte[] buffer, isize offset, isize count) {
        if offset < 0 or count < 0 or offset > buffer.length() or
           count > buffer.length() - offset {
            throw IndexException();
        }
        if count == 0 { return Ok(0); }
        bool saw_newline = false;
        isize i = 0;
        while i < count {
            if this.used >= this.buffer.length() {
                match this.flush() {
                    Err(e): { return Err(move e); }
                    Ok(_): { }
                }
            }
            byte value = buffer[offset + i];
            this.buffer[this.used] = value;
            this.used += 1;
            if value == 10 { saw_newline = true; }
            i += 1;
        }
        if this.line_mode and saw_newline {
            match this.flush() {
                Err(e): { return Err(move e); }
                Ok(_): { }
            }
        }
        return Ok(count);
    }

    public Result<Void, IoError> flush() {
        isize done = 0;
        while done < this.used {
            Result<isize, IoError> step = Ok(0);
            // SAFETY: buffer is live and holds this.used bytes; done < used.
            unsafe {
                step = __std_write(this.handle, this.buffer.ptr() + done, this.used - done);
            }
            match step {
                Ok(n): {
                    if n <= 0 { return Err(__io_error(IoErrorKind.WriteZero)); }
                    done += n;
                }
                Err(e): { return Err(move e); }
            }
        }
        this.used = 0;
        return Ok(Void());
    }

    public void __flush_best_effort() {
        isize done = 0;
        while done < this.used {
            Result<isize, IoError> step = Ok(0);
            // SAFETY: buffer is live and holds this.used bytes; done < used.
            unsafe {
                step = __std_write_sync(this.handle, this.buffer.ptr() + done,
                                        this.used - done);
            }
            match step {
                Ok(n): {
                    if n <= 0 { break; }
                    done += n;
                }
                Err(_): { break; }
            }
        }
        this.used = 0;
    }

    public ~Stdout() {
        this.__flush_best_effort();
    }
}

public class Stderr : IWriter {
private:
    ulong handle;
    bool terminal;

public:
    public Stderr() {
        this.handle = __std_handle(2);
        this.terminal = __std_is_terminal(this.handle);
    }

    public bool is_terminal() const { return terminal; }

    public Result<isize, IoError> write(const byte[] buffer, isize offset, isize count) {
        if offset < 0 or count < 0 or offset > buffer.length() or
           count > buffer.length() - offset {
            throw IndexException();
        }
        if count == 0 { return Ok(0); }
        Result<isize, IoError> wrote = Ok(0);
        // SAFETY: buffer is live and offset+count is in bounds.
        unsafe { wrote = __std_write(this.handle, buffer.ptr() + offset, count); }
        return wrote;
    }
}

unsafe Stdin __stdin_instance = null;
unsafe Stdout __stdout_instance = null;
unsafe Stderr __stderr_instance = null;

public Stdin stdin() {
    // SAFETY: lazy process-wide handle; a benign first-use race in 0.1.
    unsafe {
        if __stdin_instance == null { __stdin_instance = new Stdin(); }
        return __stdin_instance;
    }
}

public Stdout stdout() {
    // SAFETY: lazy process-wide handle; a benign first-use race in 0.1.
    unsafe {
        if __stdout_instance == null { __stdout_instance = new Stdout(); }
        return __stdout_instance;
    }
}

public Stderr stderr() {
    // SAFETY: lazy process-wide handle; a benign first-use race in 0.1.
    unsafe {
        if __stderr_instance == null { __stderr_instance = new Stderr(); }
        return __stderr_instance;
    }
}

private void __flush_stdout_at_exit() {
    // SAFETY: unit cleanup runs after main; the handle is null if stdout was never used.
    unsafe {
        if __stdout_instance != null { __stdout_instance.__flush_best_effort(); }
    }
}

private nocopy nomove struct __StdoutExitFlush {
    __StdoutExitFlush() { }
    ~__StdoutExitFlush() {
        __flush_stdout_at_exit();
    }
}

private unsafe __StdoutExitFlush __stdout_exit_flush = __StdoutExitFlush();

