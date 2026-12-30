// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.mem;
use std.cursors;
use std.comptime;
use cstd.errno;

private extern void* memmove(void* destination, const void* source, usize count);

// The blocking offload path needs the task runtime, which only exists on x86_64
// Windows/Linux; other targets call the blocking primitives directly.
#if not is_single_threaded and ((target_arch == TargetArch.X86_64 and target_os != TargetOS.MacOS) or (target_arch == TargetArch.AArch64 and target_os != TargetOS.Windows)) {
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

// Checked non-negative position arithmetic for seek(): base is a non-negative position
// and offset may be negative; overflow or a negative result returns None.
internal Option<isize> __checked_seek_position(isize base, isize offset) {
    const isize maximum = 0x7FFFFFFFFFFFFFFF as isize;
    if base < 0 { return None; }
    if offset > 0 {
        if offset > maximum - base { return None; }
    } else if offset < 0 {
        if offset < -base { return None; }
    }
    return Some(base + offset);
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
    // Any accepted bytes must be reported as Ok(n); Err means this call accepted none.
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
        // SAFETY: ownership of the inner reader moves out; the wrapper is invalid afterwards.
        unsafe { return move this.inner; }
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
    bool failed;
    IoErrorKind error_kind;
    int error_code;

    private IoError __stored_error() const {
        return IoError(kind = error_kind, raw_code = error_code);
    }

    // The inner write failed after it may have accepted an unknown prefix; keep no
    // buffered bytes so retry/destructor cannot send any of them a second time.
    private IoError __poison(IoErrorKind kind, int code) {
        this.failed = true;
        this.error_kind = kind;
        this.error_code = code;
        this.used = 0;
        return IoError(kind = kind, raw_code = code);
    }

    private Result<isize, IoError> __pass_write(const byte[] buffer, isize offset,
                                                isize count) {
        Result<isize, IoError> step = Ok(0);
        try {
            step = this.inner.write(buffer, offset, count);
        } catch (Exception error) {
            this.__poison(IoErrorKind.Other, 0);
            throw;
        }
        match step {
            Ok(n): { return Ok(n); }
            Err(e): {
                this.__poison(e.kind, e.raw_code);
                return Err(this.__stored_error());
            }
        }
        return Err(this.__stored_error());
    }

public:
    public BufferedWriter(W writer) {
        this.inner = move writer;
        this.buffer = new byte[DEFAULT_BUFFER_SIZE];
        this.used = 0;
        this.failed = false;
        this.error_kind = IoErrorKind.UnexpectedEof;
        this.error_code = 0;
    }

    public BufferedWriter(W writer, isize buffer_size) {
        if buffer_size <= 0 { throw InvalidOperationException(); }
        this.inner = move writer;
        this.buffer = new byte[buffer_size];
        this.used = 0;
        this.failed = false;
        this.error_kind = IoErrorKind.UnexpectedEof;
        this.error_code = 0;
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
        if this.failed { return Err(this.__stored_error()); }
        if count == 0 { return Ok(0); }
        if this.used == 0 and count >= this.buffer.length() {
            // Large write with an empty buffer: pass straight through.
            return this.__pass_write(buffer, offset, count);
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
            return this.__pass_write(buffer, offset, count);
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
        if this.failed { return Err(this.__stored_error()); }
        if this.used > 0 {
            isize done = 0;
            while done < this.used {
                Result<isize, IoError> step = Ok(0);
                try {
                    step = this.inner.write(this.buffer, done, this.used - done);
                } catch (Exception error) {
                    this.__poison(IoErrorKind.Other, 0);
                    throw;
                }
                match step {
                    Ok(n): {
                        if n < 0 or n > this.used - done {
                            this.__poison(IoErrorKind.Other, 0);
                            throw InvalidOperationException();
                        }
                        if n == 0 {
                            this.__poison(IoErrorKind.WriteZero, 0);
                            return Err(this.__stored_error());
                        }
                        done += n;
                    }
                    Err(e): {
                        this.__poison(e.kind, e.raw_code);
                        return Err(this.__stored_error());
                    }
                }
            }
            this.used = 0;
        }
        // Push anything the inner writer still buffers (for example a buffered File) down
        // to its sink too; a poison failure is sticky like a buffered write failure.
        Result<Void, IoError> inner_flush = Ok(Void());
        try {
            inner_flush = this.inner.flush();
        } catch (Exception error) {
            this.__poison(IoErrorKind.Other, 0);
            throw;
        }
        match inner_flush {
            Ok(_): { return Ok(Void()); }
            Err(e): {
                this.__poison(e.kind, e.raw_code);
                return Err(this.__stored_error());
            }
        }
        return Ok(Void());
    }

    public ~BufferedWriter() {
        // Best effort: destructor cannot report errors (callers must call flush()).
        if this.failed {
            this.used = 0;
        } else if this.used > 0 {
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
        // SAFETY: source holds n readable bytes; destination holds count writable bytes.
        unsafe {
            memmove((buffer.ptr() + offset) as void*,
                    (this.data.ptr() + this.begin + this.pos) as const void*,
                    n as usize);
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
        match __checked_seek_position(base, offset) {
            Some(target): {
                if target < 0 or target > this.len {
                    return Err(__io_error(IoErrorKind.InvalidInput));
                }
                this.pos = target;
                return Ok(target);
            }
            None: { return Err(__io_error(IoErrorKind.InvalidInput)); }
        }
        return Err(__io_error(IoErrorKind.InvalidInput));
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
        // SAFETY: source holds n readable bytes; destination holds n writable bytes.
        unsafe {
            memmove((this.data.ptr() + this.pos) as void*,
                    (buffer.ptr() + offset) as const void*,
                    n as usize);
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
        match __checked_seek_position(base, offset) {
            Some(target): {
                if target < 0 or target > this.data.length() {
                    return Err(__io_error(IoErrorKind.InvalidInput));
                }
                this.pos = target;
                return Ok(target);
            }
            None: { return Err(__io_error(IoErrorKind.InvalidInput)); }
        }
        return Err(__io_error(IoErrorKind.InvalidInput));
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
    private extern uint GetConsoleCP();
    private extern uint GetConsoleOutputCP();
    private extern int SetConsoleCP(uint code_page);
    private extern int SetConsoleOutputCP(uint code_page);

    private const uint __CP_UTF8 = 65001u;
    private unsafe bool __console_cp_saved = false;
    private unsafe uint __saved_console_cp = 0u;
    private unsafe uint __saved_console_output_cp = 0u;

    // Standard streams are UTF-8 byte streams; switch console handles to code page 65001
    // and restore the previous code pages at normal exit.
    private void __std_prepare_console(ulong handle) {
        uint mode = 0u;
        int ok = 0;
        // SAFETY: GetConsoleMode writes one uint through mode for a console handle.
        unsafe { ok = GetConsoleMode(handle as void*, &mode); }
        if ok == 0 { return; }
        // SAFETY: console code page accessors are process-wide and valid on a console.
        unsafe {
            if not __console_cp_saved {
                __saved_console_cp = GetConsoleCP();
                __saved_console_output_cp = GetConsoleOutputCP();
                __console_cp_saved = true;
            }
            SetConsoleCP(__CP_UTF8);
            SetConsoleOutputCP(__CP_UTF8);
        }
    }

    private void __std_restore_console() {
        // SAFETY: restores the code pages saved by __std_prepare_console.
        unsafe {
            if __console_cp_saved {
                SetConsoleCP(__saved_console_cp);
                SetConsoleOutputCP(__saved_console_output_cp);
                __console_cp_saved = false;
            }
        }
    }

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
        uint want = count as uint;
        if count > 4294967295 as isize { want = 4294967295u; }
        uint got = 0u;
        int ok = 0;
        // SAFETY: buffer points to count writable bytes; handle is a live standard handle.
        unsafe { ok = ReadFile(handle as void*, buffer as void*, want, &got, null); }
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
        uint want = count as uint;
        if count > 4294967295 as isize { want = 4294967295u; }
        uint wrote = 0u;
        int ok = 0;
        // SAFETY: buffer points to count readable bytes; handle is a live standard handle.
        unsafe { ok = WriteFile(handle as void*, buffer as void*, want, &wrote, null); }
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

    private void __std_prepare_console(ulong handle) { }
    private void __std_restore_console() { }

#if target_os == TargetOS.Linux {
    private const int __ERRNO_EAGAIN = 11;
    private const int __ERRNO_ETIMEDOUT = 110;
}
#else {
    private const int __ERRNO_EAGAIN = 35;
    private const int __ERRNO_ETIMEDOUT = 60;
}

    private IoErrorKind __map_std_errno(int code) {
        if code == 13 { return IoErrorKind.PermissionDenied; }
        if code == 22 or code == 9 { return IoErrorKind.InvalidInput; }
        if code == 32 { return IoErrorKind.BrokenPipe; }
        if code == 4 { return IoErrorKind.Interrupted; }
        if code == __ERRNO_EAGAIN { return IoErrorKind.WouldBlock; }
        if code == __ERRNO_ETIMEDOUT { return IoErrorKind.TimedOut; }
        return IoErrorKind.Other;
    }

    private Result<isize, IoError> __std_read_sync(ulong handle, byte* buffer, isize count) {
        if count <= 0 { return Ok(0); }
        while true {
            isize got = 0;
            // SAFETY: buffer points to count writable bytes; handle is a live fd.
            unsafe { got = read(handle as int, buffer as void*, count as usize); }
            if got >= 0 { return Ok(got); }
            int code = 0;
            // SAFETY: errno_ptr returns the calling thread's errno slot.
            unsafe { code = *errno_ptr(); }
            if code == 4 { continue; }
            return Err(__os_error(__map_std_errno(code), code));
        }
        return Ok(0);
    }

    private Result<isize, IoError> __std_write_sync(ulong handle, const byte* buffer,
                                                    isize count) {
        if count <= 0 { return Ok(0); }
        while true {
            isize wrote = 0;
            // SAFETY: buffer points to count readable bytes; handle is a live fd.
            unsafe { wrote = write(handle as int, buffer as const void*, count as usize); }
            if wrote >= 0 { return Ok(wrote); }
            int code = 0;
            // SAFETY: errno_ptr returns the calling thread's errno slot.
            unsafe { code = *errno_ptr(); }
            if code == 4 { continue; }
            return Err(__os_error(__map_std_errno(code), code));
        }
        return Ok(0);
    }
}
#else {
    #error "std.io: no standard-stream backend for this target"
}

// Offload jobs copy caller data into job-owned buffers; cap each job copy so a huge
// single read/write does not double peak memory (short reads/writes are legal).
internal const isize __OFFLOAD_IO_CHUNK = 65536;

// Shared state for one offload read: the job owns the data buffer and releases its
// reference when done; the waiting task keeps a reference while it copies the result.
// Detaching on task cancellation is then memory-safe (the last release frees the state).
internal struct __OffloadReadState {
    byte* data;
    isize count;
    isize capacity;
    uint refs;
}

#if not is_single_threaded and ((target_arch == TargetArch.X86_64 and target_os != TargetOS.MacOS) or (target_arch == TargetArch.AArch64 and target_os != TargetOS.Windows)) {
    internal __OffloadReadState* __offload_read_state_alloc(isize capacity) {
        __OffloadReadState* state = null;
        // SAFETY: raw allocation for one POD read state.
        unsafe { state = alloc_object_array<__OffloadReadState>(1); }
        if state == null { throw OutOfMemoryException(); }
        byte* data = null;
        try {
            // SAFETY: raw storage for capacity bytes.
            unsafe { data = alloc_object_array<byte>(capacity); }
        } catch (Exception error) {
            // SAFETY: state is a raw allocation not shared yet.
            unsafe { free_object_array<__OffloadReadState>(state, 1); }
            throw;
        }
        // SAFETY: state is the live raw read-state allocation.
        unsafe {
            state->data = data;
            state->count = 0;
            state->capacity = capacity;
            state->refs = 1u;
        }
        return state;
    }

    internal void __offload_read_state_add_ref(__OffloadReadState* state) {
        // SAFETY: state points to a live read state and refs is its aligned atomic word.
        unsafe { atomic_fetch_add<uint>(&state->refs, 1u, MemoryOrder.Relaxed); }
    }

    internal void __offload_read_state_release(__OffloadReadState* state) {
        uint old = 0u;
        // SAFETY: state points to a live read state and refs is its aligned atomic word.
        unsafe { old = atomic_fetch_sub<uint>(&state->refs, 1u, MemoryOrder.AcqRel); }
        if old == 1u {
            // SAFETY: state is the live read state; data/capacity are its owned buffer.
            unsafe {
                if state->data != null {
                    free_object_array<byte>(state->data, state->capacity);
                }
            }
            // SAFETY: state is the live raw state allocation.
            unsafe { free_object_array<__OffloadReadState>(state, 1); }
        }
    }

    private Fiber<Result<isize, IoError>> __spawn_std_read_job(
        ulong handle, __OffloadReadState* state) {
        try {
            return blocking<Result<isize, IoError>>(
                lambda [handle, state] () => {
                    Result<isize, IoError> result = Ok(0);
                    try {
                        // SAFETY: state->data holds state->capacity writable raw bytes.
                        unsafe {
                            result = __std_read_sync(handle, state->data, state->capacity);
                        }
                    } catch (Exception error) {
                        __offload_read_state_release(state);
                        throw;
                    }
                    match result {
                        Ok(n): {
                            // SAFETY: state is live and owned by this job reference.
                            unsafe { state->count = n; }
                            __offload_read_state_release(state);
                            return Ok(n);
                        }
                        Err(e): {
                            __offload_read_state_release(state);
                            return Err(move e);
                        }
                    }
                    return Err(__io_error(IoErrorKind.Other));
                });
        } catch (Exception error) {
            __offload_read_state_release(state);
            throw;
        }
    }

    // A cancelled standard-input read leaves its still-running job here (standard input
    // is a process-wide handle, and Stdin always reads a full internal buffer). The next
    // read adopts the job instead of starting a second OS read that would race and lose
    // the bytes the old job was waiting for.
    unsafe Fiber<Result<isize, IoError>> __std_read_pending_job = null;
    unsafe __OffloadReadState* __std_read_pending_state = null;
    unsafe ulong __std_read_pending_handle = 0ul;

    private Result<isize, IoError> __std_read(ulong handle, byte* buffer, isize count) {
        if count <= 0 { return __std_read_sync(handle, buffer, count); }
        if count > __OFFLOAD_IO_CHUNK { count = __OFFLOAD_IO_CHUNK; }

        bool adopt = false;
        Fiber<Result<isize, IoError>> pending_job = null;
        __OffloadReadState* pending_state = null;
        // SAFETY: the pending slots are the process-wide handoff cell for standard input.
        unsafe {
            if __std_read_pending_job != null and __std_read_pending_handle == handle {
                pending_job = __std_read_pending_job;
                pending_state = __std_read_pending_state;
                __std_read_pending_job = null;
                __std_read_pending_state = null;
                __std_read_pending_handle = 0ul;
                adopt = true;
            }
        }
        if adopt {
            Result<Result<isize, IoError>, JoinError> joined =
                Ok(Err(__io_error(IoErrorKind.Other)));
            try {
                joined = pending_job.join();
            } catch (InvalidOperationException error) {
                // SAFETY: hand the job/state back to the next reader (still one caller ref).
                unsafe {
                    __std_read_pending_job = pending_job;
                    __std_read_pending_state = pending_state;
                    __std_read_pending_handle = handle;
                }
                return Err(__io_error(IoErrorKind.Canceled));
            } catch (Exception error) {
                __offload_read_state_release(pending_state);
                throw;
            }
            match move joined {
                Ok(result): {
                    match result {
                        Ok(n): {
                            if n < 0 or n > count {
                                __offload_read_state_release(pending_state);
                                return Err(__io_error(IoErrorKind.Other));
                            }
                            isize i = 0;
                            // SAFETY: state->data holds n readable bytes; buffer holds count writable bytes.
                            unsafe {
                                while i < n { buffer[i] = pending_state->data[i]; i += 1; }
                            }
                            __offload_read_state_release(pending_state);
                            return Ok(n);
                        }
                        Err(e): {
                            __offload_read_state_release(pending_state);
                            return Err(move e);
                        }
                    }
                }
                Err(_): {
                    __offload_read_state_release(pending_state);
                    return Err(__io_error(IoErrorKind.Other));
                }
            }
        }

        __OffloadReadState* state = __offload_read_state_alloc(count);
        __offload_read_state_add_ref(state);
        Fiber<Result<isize, IoError>> job = null;
        try {
            job = __spawn_std_read_job(handle, state);
        } catch (Exception error) {
            __offload_read_state_release(state);
            throw;
        }
        // Publish before waiting: if this read is cancelled, the next read adopts the job
        // and receives the bytes instead of losing them in a detached private buffer.
        // SAFETY: the pending cell takes a shared reference to the job/state while joining.
        unsafe {
            __std_read_pending_job = job;
            __std_read_pending_state = state;
            __std_read_pending_handle = handle;
        }
        Result<Result<isize, IoError>, JoinError> joined =
            Ok(Err(__io_error(IoErrorKind.Other)));
        try {
            joined = job.join();
        } catch (InvalidOperationException error) {
            return Err(__io_error(IoErrorKind.Canceled));
        } catch (Exception error) {
            // SAFETY: no reader owns the pending job any more; release our references.
            unsafe {
                __std_read_pending_job = null;
                __std_read_pending_state = null;
                __std_read_pending_handle = 0ul;
            }
            __offload_read_state_release(state);
            throw;
        }
        // SAFETY: the join completed (or failed via JoinError); clear the pending cell.
        unsafe {
            __std_read_pending_job = null;
            __std_read_pending_state = null;
            __std_read_pending_handle = 0ul;
        }
        match move joined {
            Ok(result): {
                match result {
                    Ok(n): {
                        if n < 0 or n > count {
                            __offload_read_state_release(state);
                            return Err(__io_error(IoErrorKind.Other));
                        }
                        isize i = 0;
                        // SAFETY: state->data holds n readable bytes; buffer holds count writable bytes.
                        unsafe {
                            while i < n { buffer[i] = state->data[i]; i += 1; }
                        }
                        __offload_read_state_release(state);
                        return Ok(n);
                    }
                    Err(e): {
                        __offload_read_state_release(state);
                        return Err(move e);
                    }
                }
            }
            Err(_): {
                __offload_read_state_release(state);
                return Err(__io_error(IoErrorKind.Other));
            }
        }
    }

    private Fiber<Result<isize, IoError>> __spawn_std_write_job(
        ulong handle, byte* owned, isize count) {
        try {
            return blocking<Result<isize, IoError>>(
                lambda [handle, owned, count] () => {
                    Result<isize, IoError> result = Ok(0);
                    try {
                        // SAFETY: owned holds count readable bytes copied for this job.
                        unsafe { result = __std_write_sync(handle, owned, count); }
                    } catch (Exception error) {
                        // SAFETY: owned is the job-owned copy; release before rethrow.
                        unsafe { free_object_array<byte>(owned, count); }
                        throw;
                    }
                    // SAFETY: owned is the job-owned copy; release after the call.
                    unsafe { free_object_array<byte>(owned, count); }
                    return result;
                });
        } catch (Exception error) {
            // SAFETY: blocking() failed before taking ownership of the copy.
            unsafe { free_object_array<byte>(owned, count); }
            throw;
        }
    }

    private Result<isize, IoError> __std_write(ulong handle, const byte* buffer, isize count) {
        if count <= 0 { return __std_write_sync(handle, buffer, count); }
        if count > __OFFLOAD_IO_CHUNK { count = __OFFLOAD_IO_CHUNK; }
        byte* owned = null;
        // SAFETY: count > 0 raw allocation for the job-owned write copy.
        unsafe { owned = alloc_object_array<byte>(count); }
        isize i = 0;
        // SAFETY: buffer holds count readable bytes; owned holds count writable bytes.
        unsafe { while i < count { owned[i] = buffer[i]; i += 1; } }
        Fiber<Result<isize, IoError>> job = __spawn_std_write_job(handle, owned, count);
        Result<Result<isize, IoError>, JoinError> joined =
            Ok(Err(__io_error(IoErrorKind.Other)));
        try {
            joined = job.join();
        } catch (InvalidOperationException error) {
            return Err(__io_error(IoErrorKind.Canceled));
        }
        match move joined {
            Ok(result): { return result; }
            Err(_): { return Err(__io_error(IoErrorKind.Other)); }
        }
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

public class Stdin : IReader, IBufferedReader {
private:
    ulong handle;
    byte[] buffer;
    isize pos;
    isize limit;

public:
    public Stdin() {
        this.handle = __std_handle(0);
        __std_prepare_console(this.handle);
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
    bool failed;
    IoErrorKind error_kind;
    int error_code;

    private IoError __stored_error() const {
        return IoError(kind = error_kind, raw_code = error_code);
    }

    private IoError __fail(IoErrorKind kind, int code) {
        this.failed = true;
        this.error_kind = kind;
        this.error_code = code;
        return IoError(kind = kind, raw_code = code);
    }

public:
    public Stdout() {
        this.handle = __std_handle(1);
        __std_prepare_console(this.handle);
        this.terminal = __std_is_terminal(this.handle);
        this.line_mode = this.terminal;
        this.buffer = new byte[DEFAULT_BUFFER_SIZE];
        this.used = 0;
        this.failed = false;
        this.error_kind = IoErrorKind.Other;
        this.error_code = 0;
    }

    public bool is_terminal() const { return terminal; }

    public Result<isize, IoError> write(const byte[] buffer, isize offset, isize count) {
        if offset < 0 or count < 0 or offset > buffer.length() or
           count > buffer.length() - offset {
            throw IndexException();
        }
        if this.failed { return Err(this.__stored_error()); }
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

    private void __drop_flushed(isize done) {
        if done <= 0 { return; }
        const isize remaining = this.used - done;
        isize i = 0;
        while i < remaining {
            this.buffer[i] = this.buffer[done + i];
            i += 1;
        }
        this.used = remaining;
    }

    public Result<Void, IoError> flush() {
        if this.failed { return Err(this.__stored_error()); }
        isize done = 0;
        while done < this.used {
            Result<isize, IoError> step = Ok(0);
            // SAFETY: buffer is live and holds this.used bytes; done < used.
            unsafe {
                step = __std_write(this.handle, this.buffer.ptr() + done, this.used - done);
            }
            match step {
                Ok(n): {
                    if n <= 0 {
                        this.__drop_flushed(done);
                        return Err(this.__fail(IoErrorKind.WriteZero, 0));
                    }
                    if n > this.used - done {
                        this.__drop_flushed(done);
                        return Err(this.__fail(IoErrorKind.Other, 0));
                    }
                    done += n;
                }
                Err(e): {
                    this.__drop_flushed(done);
                    return Err(this.__fail(e.kind, e.raw_code));
                }
            }
        }
        this.used = 0;
        return Ok(Void());
    }

    public void __flush_best_effort() {
        if this.failed {
            this.used = 0;
            return;
        }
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
        __std_prepare_console(this.handle);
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
    // SAFETY: lazy process-wide handle; not synchronized across tasks/threads (io-api §6).
    unsafe {
        if __stdin_instance == null { __stdin_instance = new Stdin(); }
        return __stdin_instance;
    }
}

public Stdout stdout() {
    // SAFETY: lazy process-wide handle; not synchronized across tasks/threads (io-api §6).
    unsafe {
        if __stdout_instance == null { __stdout_instance = new Stdout(); }
        return __stdout_instance;
    }
}

public Stderr stderr() {
    // SAFETY: lazy process-wide handle; not synchronized across tasks/threads (io-api §6).
    unsafe {
        if __stderr_instance == null { __stderr_instance = new Stderr(); }
        return __stderr_instance;
    }
}

// print/println serialization for std.fmt: the calls share stdout()'s buffered Stdout
// object (and its exit flush) and are serialized as whole calls on concurrency-capable
// builds. Direct std.io.stdout() calls do not take this lock.
#if not is_single_threaded and ((target_arch == TargetArch.X86_64 and target_os != TargetOS.MacOS) or (target_arch == TargetArch.AArch64 and target_os != TargetOS.Windows)) {
    extern int muc_rt_wait32(void* address, uint expected, long timeout_ns);
    extern void muc_rt_wake32(void* address, int count);

    private unsafe uint __stdout_print_lock_word = 0u;

    private bool __stdout_print_lock() {
        uint* state = null;
        // SAFETY: the lock word is a process-lifetime aligned static.
        unsafe { state = &__stdout_print_lock_word; }
        while true {
            uint expected = 0u;
            bool acquired = false;
            // SAFETY: state points to a live naturally aligned lock word.
            unsafe {
                acquired = atomic_compare_exchange<uint>(state, expected, 1u,
                                                          MemoryOrder.Acquire,
                                                          MemoryOrder.Relaxed);
            }
            if acquired { return true; }
            if expected != 0u {
                // SAFETY: wait on the lock word until the holder publishes the release.
                unsafe {
                    if muc_rt_wait32(state as void*, expected, -1L) != 0 {
                        return false;
                    }
                }
            }
        }
        return false;
    }

    private void __stdout_print_unlock() {
        uint* state = null;
        // SAFETY: the lock word is a process-lifetime aligned static.
        unsafe { state = &__stdout_print_lock_word; }
        // SAFETY: state is the lock word held by this print call.
        unsafe { atomic_store<uint>(state, 0u, MemoryOrder.Release); }
        // SAFETY: wake one parked print caller after the release is published.
        unsafe { muc_rt_wake32(state as void*, 1); }
    }
}
#else {
    private bool __stdout_print_lock() { return true; }
    private void __stdout_print_unlock() { }
}

private Result<Void, IoError> __stdout_print_locked(const String text, bool newline) {
    if not __stdout_print_lock() { return Err(__io_error(IoErrorKind.Canceled)); }
    Result<Void, IoError> result = Ok(Void());
    try {
        Stdout stream = stdout();
        match stream.write_string(text) {
            Ok(_): {
                if newline {
                    byte[] nl = [10];
                    result = stream.write_all(nl, 0, 1);
                }
            }
            Err(e): { result = Err(move e); }
        }
    } catch (Exception error) {
        __stdout_print_unlock();
        throw;
    }
    __stdout_print_unlock();
    return result;
}

internal Result<Void, IoError> __stdout_print_string(const String text) {
    return __stdout_print_locked(text, false);
}

internal Result<Void, IoError> __stdout_println_string(const String text) {
    return __stdout_print_locked(text, true);
}

private void __flush_stdout_at_exit() {
    // SAFETY: unit cleanup runs after main; the handle is null if stdout was never used.
    unsafe {
        if __stdout_instance != null { __stdout_instance.__flush_best_effort(); }
    }
    __std_restore_console();
}

private nocopy nomove struct __StdoutExitFlush {
    __StdoutExitFlush() { }
    ~__StdoutExitFlush() {
        __flush_stdout_at_exit();
    }
}

private unsafe __StdoutExitFlush __stdout_exit_flush = __StdoutExitFlush();

