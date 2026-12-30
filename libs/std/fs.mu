// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.mem;
use std.io;
use std.comptime;
use cstd.errno;

// The blocking offload path needs the task runtime, which only exists on x86_64
// Windows/Linux; other targets call the blocking primitives directly.
#if not is_single_threaded and ((target_arch == TargetArch.X86_64 and target_os != TargetOS.MacOS) or (target_arch == TargetArch.AArch64 and target_os != TargetOS.Windows)) {
    use std.fiber;
}

// std.fs — file system handles. See spec/lib_spec/fs-api.md (File + FileOpenOptions).
//
// `File` is a one-stop byte handle: buffered by default (`FileOpenOptions.buffer_size`,
// 0 = unbuffered), implements IReader / IWriter / ISeek / IBufferedReader, and performs
// blocking OS calls through the runtime blocking offload pool on targets with a task
// runtime so carrier tasks are not stalled.

public struct FileOpenOptions {
    public const bool readable = false;
    public const bool writable = false;
    public const bool create = false;
    public const bool truncate = false;
    public const bool append = false;
    public const isize buffer_size = 8192;
}

// OS path APIs take NUL-terminated strings; an embedded NUL would silently truncate the
// path to a different file, so reject it before conversion/copying.
private bool __path_has_nul(const String path) {
    const isize len = path.length();
    // SAFETY: path bytes are readable for len.
    unsafe {
        byte* raw = path.__bytes_data();
        isize i = 0;
        while i < len {
            if raw[i] == 0 { return true; }
            i += 1;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Platform raw file primitives. All return Result and never throw.
// handle is an opaque pointer-sized value: Windows HANDLE or POSIX fd.

#if target_os == TargetOS.Windows {
    private extern void* CreateFileW(const ushort* name, uint access, uint share,
                                     void* security, uint creation, uint flags,
                                     void* template_file);
    private extern int ReadFile(void* handle, void* buffer, uint count, uint* read_count,
                                void* overlapped);
    private extern int WriteFile(void* handle, const void* buffer, uint count,
                                 uint* written_count, void* overlapped);
    private extern int SetFilePointerEx(void* handle, long distance, long* new_position,
                                        uint method);
    private extern int CloseHandle(void* handle);
    private extern uint GetLastError();
    private extern int MultiByteToWideChar(uint code_page, uint flags, const char* source,
                                           int source_len, ushort* destination,
                                           int destination_len);

    private const uint __GENERIC_READ = 0x80000000u;
    private const uint __GENERIC_WRITE = 0x40000000u;
    private const uint __FILE_SHARE_ALL = 7u;
    private const uint __FILE_ATTRIBUTE_NORMAL = 0x80u;
    private const uint __CREATE_ALWAYS = 2u;
    private const uint __OPEN_EXISTING = 3u;
    private const uint __OPEN_ALWAYS = 4u;
    private const uint __TRUNCATE_EXISTING = 5u;
    private const uint __CP_UTF8 = 65001u;

    private IoErrorKind __map_win_error(uint code) {
        if code == 2u or code == 3u or code == 267u { return IoErrorKind.NotFound; }
        if code == 5u { return IoErrorKind.PermissionDenied; }
        if code == 80u or code == 183u { return IoErrorKind.AlreadyExists; }
        if code == 123u or code == 87u or code == 6u { return IoErrorKind.InvalidInput; }
        if code == 109u or code == 232u { return IoErrorKind.BrokenPipe; }
        if code == 50u { return IoErrorKind.Unsupported; }
        if code == 995u { return IoErrorKind.Canceled; }
        if code == 1460u { return IoErrorKind.TimedOut; }
        return IoErrorKind.Other;
    }

    private Result<ulong, IoError> __os_open(const String path, FileOpenOptions options) {
        if __path_has_nul(path) {
            return Err(IoError(kind = IoErrorKind.InvalidInput, raw_code = 0));
        }
        const isize len = path.length();
        byte* raw = null;
        // SAFETY: the string stays alive during the conversion; bytes are readable for len.
        unsafe { raw = path.__bytes_data(); }
        int wide_len = 0;
        // SAFETY: query the UTF-16 length; no destination buffer yet.
        unsafe {
            wide_len = MultiByteToWideChar(__CP_UTF8, 0u, raw as char*, len as int, null, 0);
        }
        if wide_len <= 0 { return Err(IoError(kind = IoErrorKind.InvalidInput, raw_code = 0)); }
        ushort[] wide = new ushort[wide_len + 1];
        // SAFETY: wide has wide_len+1 slots; conversion writes wide_len code units.
        unsafe {
            if MultiByteToWideChar(__CP_UTF8, 0u, raw as char*, len as int, wide.ptr(),
                                   wide_len) <= 0 {
                return Err(IoError(kind = IoErrorKind.InvalidInput, raw_code = 0));
            }
            wide[wide_len] = 0;
        }
        uint access = 0u;
        if options.readable { access = access | __GENERIC_READ; }
        if options.writable { access = access | __GENERIC_WRITE; }
        uint creation = __OPEN_EXISTING;
        if options.truncate {
            if options.create { creation = __CREATE_ALWAYS; }
            else { creation = __TRUNCATE_EXISTING; }
        } else if options.create {
            creation = __OPEN_ALWAYS;
        }
        void* handle = null;
        // SAFETY: wide is a NUL-terminated UTF-16 path; the extern consumes it synchronously.
        unsafe {
            handle = CreateFileW(wide.ptr(), access, __FILE_SHARE_ALL, null, creation,
                                 __FILE_ATTRIBUTE_NORMAL, null);
        }
        if (handle as ulong) == 0xFFFFFFFFFFFFFFFFul {
            uint code = 0u;
            // SAFETY: read the calling thread's last error after CreateFileW failed.
            unsafe { code = GetLastError(); }
            return Err(__os_error(__map_win_error(code), code as int));
        }
        return Ok(handle as ulong);
    }

    private Result<isize, IoError> __os_read(ulong handle, byte* buffer, isize count) {
        if count <= 0 { return Ok(0); }
        uint want = count as uint;
        if count > 4294967295 as isize { want = 4294967295u; }
        uint got = 0u;
        int ok = 0;
        // SAFETY: buffer points to count writable bytes; handle is a live file handle.
        unsafe { ok = ReadFile(handle as void*, buffer as void*, want, &got, null); }
        if ok == 0 {
            uint code = 0u;
            // SAFETY: read the calling thread's last error after ReadFile failed.
            unsafe { code = GetLastError(); }
            if code == 38u { return Ok(0); }   // ERROR_HANDLE_EOF
            return Err(__os_error(__map_win_error(code), code as int));
        }
        return Ok(got as isize);
    }

    private Result<isize, IoError> __os_write(ulong handle, const byte* buffer, isize count) {
        if count <= 0 { return Ok(0); }
        uint want = count as uint;
        if count > 4294967295 as isize { want = 4294967295u; }
        uint wrote = 0u;
        int ok = 0;
        // SAFETY: buffer points to count readable bytes; handle is a live file handle.
        unsafe { ok = WriteFile(handle as void*, buffer as void*, want, &wrote, null); }
        if ok == 0 {
            uint code = 0u;
            // SAFETY: read the calling thread's last error after WriteFile failed.
            unsafe { code = GetLastError(); }
            return Err(__os_error(__map_win_error(code), code as int));
        }
        return Ok(wrote as isize);
    }

    private Result<isize, IoError> __os_seek(ulong handle, isize offset, SeekWhence whence) {
        uint method = 0u;
        match whence {
            SeekWhence.Start: { method = 0u; }
            SeekWhence.Current: { method = 1u; }
            SeekWhence.End: { method = 2u; }
        }
        long new_pos = 0;
        int ok = 0;
        // SAFETY: handle is a live file handle; new_pos is a writable local slot.
        unsafe { ok = SetFilePointerEx(handle as void*, offset as long, &new_pos, method); }
        if ok == 0 {
            uint code = 0u;
            // SAFETY: read the calling thread's last error after SetFilePointerEx failed.
            unsafe { code = GetLastError(); }
            return Err(__os_error(__map_win_error(code), code as int));
        }
        return Ok(new_pos as isize);
    }

    private Result<Void, IoError> __os_close(ulong handle) {
        int ok = 0;
        // SAFETY: handle is a live file handle owned by the File object.
        unsafe { ok = CloseHandle(handle as void*); }
        if ok == 0 {
            uint code = 0u;
            // SAFETY: read the calling thread's last error after CloseHandle failed.
            unsafe { code = GetLastError(); }
            return Err(__os_error(__map_win_error(code), code as int));
        }
        return Ok(Void());
    }
}
#elif target_os == TargetOS.Linux or target_os == TargetOS.MacOS {
    // POSIX open is variadic (mode is only consumed with O_CREAT); Darwin arm64 passes
    // variadic arguments on the stack, so the declaration must keep the `...`.
    private extern int open(const char* path, int flags, ...);
    private extern isize read(int fd, void* buffer, usize count);
    private extern isize write(int fd, const void* buffer, usize count);
    private extern long lseek(int fd, long offset, int whence);
    private extern int close(int fd);

#if target_os == TargetOS.Linux {
    private const int __O_CREAT = 64;
    private const int __O_TRUNC = 512;
    private const int __O_APPEND = 1024;
    private const int __O_CLOEXEC = 524288;
    private const int __EAGAIN = 11;
    private const int __EOPNOTSUPP = 95;
    private const int __ECONNABORTED = 103;
    private const int __ECONNRESET = 104;
    private const int __ENOTCONN = 107;
    private const int __ETIMEDOUT = 110;
    private const int __ECONNREFUSED = 111;
    private const int __EADDRINUSE = 98;
    private const int __EADDRNOTAVAIL = 99;
    private const int __ELOOP = 40;
    private const int __ENAMETOOLONG = 36;
    private const int __ENOTEMPTY = 39;
}
#else {
    private const int __O_CREAT = 512;
    private const int __O_TRUNC = 1024;
    private const int __O_APPEND = 8;
    private const int __O_CLOEXEC = 16777216;
    private const int __EAGAIN = 35;
    private const int __EOPNOTSUPP = 102;
    private const int __ECONNABORTED = 53;
    private const int __ECONNRESET = 54;
    private const int __ENOTCONN = 57;
    private const int __ETIMEDOUT = 60;
    private const int __ECONNREFUSED = 61;
    private const int __EADDRINUSE = 48;
    private const int __EADDRNOTAVAIL = 49;
    private const int __ELOOP = 62;
    private const int __ENAMETOOLONG = 63;
    private const int __ENOTEMPTY = 66;
}

    private IoErrorKind __map_posix_errno(int code) {
        if code == 2 { return IoErrorKind.NotFound; }
        if code == 13 { return IoErrorKind.PermissionDenied; }
        if code == 17 { return IoErrorKind.AlreadyExists; }
        if code == 4 { return IoErrorKind.Interrupted; }
        if code == 22 or code == 20 or code == 21 or code == 9 { return IoErrorKind.InvalidInput; }
        if code == 32 { return IoErrorKind.BrokenPipe; }
        if code == __EAGAIN { return IoErrorKind.WouldBlock; }
        if code == __ETIMEDOUT { return IoErrorKind.TimedOut; }
        if code == __ECONNREFUSED { return IoErrorKind.ConnectionRefused; }
        if code == __ECONNRESET { return IoErrorKind.ConnectionReset; }
        if code == __ECONNABORTED { return IoErrorKind.ConnectionAborted; }
        if code == __ENOTCONN { return IoErrorKind.NotConnected; }
        if code == __EADDRINUSE { return IoErrorKind.AddrInUse; }
        if code == __EADDRNOTAVAIL { return IoErrorKind.AddrNotAvailable; }
        if code == __EOPNOTSUPP { return IoErrorKind.Unsupported; }
        if code == __ELOOP or code == __ENAMETOOLONG or code == __ENOTEMPTY {
            return IoErrorKind.InvalidInput;
        }
        return IoErrorKind.Other;
    }

    private int __last_errno() {
        // SAFETY: errno_ptr returns the calling thread's errno slot.
        unsafe { return *errno_ptr(); }
    }

    private Result<ulong, IoError> __os_open(const String path, FileOpenOptions options) {
        if __path_has_nul(path) {
            return Err(IoError(kind = IoErrorKind.InvalidInput, raw_code = 0));
        }
        const isize len = path.length();
        byte[] cpath = new byte[len + 1];
        // SAFETY: copy path bytes and NUL-terminate; path stays alive during the copy.
        unsafe {
            byte* raw = path.__bytes_data();
            isize i = 0;
            while i < len { cpath[i] = raw[i]; i += 1; }
            cpath[len] = 0;
        }
        int flags = 0;
        if options.readable and options.writable { flags = 2; }
        else if options.writable { flags = 1; }
        if options.create { flags = flags | __O_CREAT; }
        if options.truncate { flags = flags | __O_TRUNC; }
        if options.append { flags = flags | __O_APPEND; }
        flags = flags | __O_CLOEXEC;
        int fd = -1;
        // SAFETY: cpath is a live NUL-terminated path; flags are valid for this OS.
        unsafe { fd = open(cpath.ptr() as char*, flags, 438u); }
        if fd < 0 {
            int code = __last_errno();
            return Err(__os_error(__map_posix_errno(code), code));
        }
        return Ok(fd as ulong);
    }

    private Result<isize, IoError> __os_read(ulong handle, byte* buffer, isize count) {
        if count <= 0 { return Ok(0); }
        while true {
            isize got = 0;
            // SAFETY: buffer points to count writable bytes; handle is a live fd.
            unsafe { got = read(handle as int, buffer as void*, count as usize); }
            if got >= 0 { return Ok(got); }
            int code = __last_errno();
            if code == 4 { continue; }
            return Err(__os_error(__map_posix_errno(code), code));
        }
        return Ok(0);
    }

    private Result<isize, IoError> __os_write(ulong handle, const byte* buffer, isize count) {
        if count <= 0 { return Ok(0); }
        while true {
            isize wrote = 0;
            // SAFETY: buffer points to count readable bytes; handle is a live fd.
            unsafe { wrote = write(handle as int, buffer as const void*, count as usize); }
            if wrote >= 0 { return Ok(wrote); }
            int code = __last_errno();
            if code == 4 { continue; }
            return Err(__os_error(__map_posix_errno(code), code));
        }
        return Ok(0);
    }

    private Result<isize, IoError> __os_seek(ulong handle, isize offset, SeekWhence whence) {
        int method = 0;
        match whence {
            SeekWhence.Start: { method = 0; }
            SeekWhence.Current: { method = 1; }
            SeekWhence.End: { method = 2; }
        }
        long pos = -1;
        // SAFETY: handle is a live fd; lseek returns the new offset or -1.
        unsafe { pos = lseek(handle as int, offset as long, method); }
        if pos < 0 {
            int code = __last_errno();
            return Err(__os_error(__map_posix_errno(code), code));
        }
        return Ok(pos as isize);
    }

    private Result<Void, IoError> __os_close(ulong handle) {
        int rc = 0;
        // SAFETY: handle is a live fd owned by the File object.
        unsafe { rc = close(handle as int); }
        if rc < 0 {
            int code = __last_errno();
            return Err(__os_error(__map_posix_errno(code), code));
        }
        return Ok(Void());
    }
}
#else {
    #error "std.fs: no file backend for this target"
}

// Bulk read/write run on the runtime blocking pool when a task runtime exists so a fiber
// task parks instead of stalling its carrier; open/seek/close are direct metadata/syscall
// operations. Bulk I/O uses job-owned buffers so task cancellation can detach the job
// safely (io cancel contract).

#if not is_single_threaded and ((target_arch == TargetArch.X86_64 and target_os != TargetOS.MacOS) or (target_arch == TargetArch.AArch64 and target_os != TargetOS.Windows)) {
    private Result<ulong, IoError> __open_handle(const String path, FileOpenOptions options) {
        return __os_open(path, options);
    }

    private Fiber<Result<isize, IoError>> __spawn_fs_read_job(
        ulong handle, __OffloadReadState* state) {
        try {
            return blocking<Result<isize, IoError>>(
                lambda [handle, state] () => {
                    Result<isize, IoError> result = Ok(0);
                    try {
                        // SAFETY: state->data holds state->capacity writable raw bytes.
                        unsafe {
                            result = __os_read(handle, state->data, state->capacity);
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

    private Result<isize, IoError> __read_handle(ulong handle, byte* buffer, isize count) {
        if count <= 0 { return __os_read(handle, buffer, count); }
        if count > __OFFLOAD_IO_CHUNK { count = __OFFLOAD_IO_CHUNK; }
        __OffloadReadState* state = __offload_read_state_alloc(count);
        __offload_read_state_add_ref(state);
        Fiber<Result<isize, IoError>> job = null;
        try {
            job = __spawn_fs_read_job(handle, state);
        } catch (Exception error) {
            __offload_read_state_release(state);
            throw;
        }
        Result<Result<isize, IoError>, JoinError> joined =
            Ok(Err(__io_error(IoErrorKind.Other)));
        try {
            joined = job.join();
        } catch (InvalidOperationException error) {
            __offload_read_state_release(state);
            return Err(__io_error(IoErrorKind.Canceled));
        } catch (Exception error) {
            __offload_read_state_release(state);
            throw;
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

    private Fiber<Result<isize, IoError>> __spawn_fs_write_job(
        ulong handle, byte* owned, isize count) {
        try {
            return blocking<Result<isize, IoError>>(
                lambda [handle, owned, count] () => {
                    Result<isize, IoError> result = Ok(0);
                    try {
                        // SAFETY: owned holds count readable bytes copied for this job.
                        unsafe { result = __os_write(handle, owned, count); }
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

    private Result<isize, IoError> __write_handle(ulong handle, const byte* buffer,
                                                  isize count) {
        if count <= 0 { return __os_write(handle, buffer, count); }
        if count > __OFFLOAD_IO_CHUNK { count = __OFFLOAD_IO_CHUNK; }
        byte* owned = null;
        // SAFETY: count > 0 raw allocation for the job-owned write copy.
        unsafe { owned = alloc_object_array<byte>(count); }
        isize i = 0;
        // SAFETY: buffer holds count readable bytes; owned holds count writable bytes.
        unsafe { while i < count { owned[i] = buffer[i]; i += 1; } }
        Fiber<Result<isize, IoError>> job = __spawn_fs_write_job(handle, owned, count);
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

    private Result<isize, IoError> __seek_handle(ulong handle, isize offset,
                                                 SeekWhence whence) {
        return __os_seek(handle, offset, whence);
    }

    private Result<Void, IoError> __close_handle(ulong handle) {
        return __os_close(handle);
    }
}
#else {
    private Result<ulong, IoError> __open_handle(const String path, FileOpenOptions options) {
        return __os_open(path, options);
    }
    private Result<isize, IoError> __read_handle(ulong handle, byte* buffer, isize count) {
        return __os_read(handle, buffer, count);
    }
    private Result<isize, IoError> __write_handle(ulong handle, const byte* buffer,
                                                  isize count) {
        return __os_write(handle, buffer, count);
    }
    private Result<isize, IoError> __seek_handle(ulong handle, isize offset,
                                                 SeekWhence whence) {
        return __os_seek(handle, offset, whence);
    }
    private Result<Void, IoError> __close_handle(ulong handle) {
        return __os_close(handle);
    }
}

private Result<Option<String>, IoError> __line_string(byte[] bytes) {
    match String.from_bytes(bytes) {
        Ok(text): { return Ok(Some(move text)); }
        Err(_): { return Err(__io_error(IoErrorKind.InvalidData)); }
    }
    return Err(__io_error(IoErrorKind.InvalidData));
}

// ---------------------------------------------------------------------------
// File

public class File : IReader, IWriter, ISeek, IBufferedReader {
private:
    ulong handle;
    bool readable;
    bool writable;
    bool append;
    bool closed;
    byte[] rbuf;
    isize rpos;
    isize rlimit;
    byte[] wbuf;
    isize wlen;

    private void __drop_flushed(isize done) {
        if done <= 0 { return; }
        const isize remaining = this.wlen - done;
        isize i = 0;
        while i < remaining {
            this.wbuf[i] = this.wbuf[done + i];
            i += 1;
        }
        this.wlen = remaining;
    }

    private Result<Void, IoError> __flush_write() {
        if this.wlen == 0 { return Ok(Void()); }
        if this.append {
            match __seek_handle(this.handle, 0, SeekWhence.End) {
                Err(e): { return Err(move e); }
                Ok(_): { }
            }
        }
        isize done = 0;
        while done < this.wlen {
            Result<isize, IoError> step = Ok(0);
            // SAFETY: wbuf is live and holds this.wlen bytes; done < wlen.
            unsafe {
                step = __write_handle(this.handle, this.wbuf.ptr() + done,
                                      this.wlen - done);
            }
            match step {
                Ok(n): {
                    if n <= 0 {
                        this.__drop_flushed(done);
                        return Err(__io_error(IoErrorKind.WriteZero));
                    }
                    if n > this.wlen - done {
                        this.__drop_flushed(done);
                        return Err(__io_error(IoErrorKind.Other));
                    }
                    done += n;
                }
                Err(e): {
                    this.__drop_flushed(done);
                    return Err(move e);
                }
            }
        }
        this.wlen = 0;
        return Ok(Void());
    }

    // Undo buffered read-ahead so a following write lands at the logical position.
    private Result<Void, IoError> __drop_read_ahead() {
        if this.rpos < this.rlimit {
            isize unread = this.rlimit - this.rpos;
            this.rpos = 0;
            this.rlimit = 0;
            match __seek_handle(this.handle, -unread, SeekWhence.Current) {
                Ok(_): { return Ok(Void()); }
                Err(e): { return Err(move e); }
            }
        }
        return Ok(Void());
    }

    private void __flush_best_effort() {
        if this.wlen == 0 { return; }
        if this.append {
            match __os_seek(this.handle, 0, SeekWhence.End) {
                Ok(_): { }
                Err(_): { return; }
            }
        }
        isize done = 0;
        while done < this.wlen {
            Result<isize, IoError> step = Ok(0);
            // SAFETY: wbuf is live and holds this.wlen bytes; done < wlen.
            unsafe {
                step = __os_write(this.handle, this.wbuf.ptr() + done, this.wlen - done);
            }
            match step {
                Ok(n): {
                    if n <= 0 { break; }
                    done += n;
                }
                Err(_): { break; }
            }
        }
        this.wlen = 0;
    }

public:
    private File() {
        this.handle = 0;
        this.readable = false;
        this.writable = false;
        this.append = false;
        this.closed = true;
        this.rpos = 0;
        this.rlimit = 0;
        this.wlen = 0;
    }

    public static Result<File, IoError> open(String path, FileOpenOptions options) {
        if options.buffer_size < 0 { throw InvalidOperationException(); }
        if not options.readable and not options.writable { throw InvalidOperationException(); }
        if (options.truncate or options.append) and not options.writable {
            throw InvalidOperationException();
        }
        match __open_handle(path, options) {
            Ok(handle): {
                File file = new File();
                file.handle = handle;
                file.readable = options.readable;
                file.writable = options.writable;
                file.append = options.append;
                file.closed = false;
                if options.buffer_size > 0 {
                    file.rbuf = new byte[options.buffer_size];
                    file.wbuf = new byte[options.buffer_size];
                }
                return Ok(move file);
            }
            Err(e): { return Err(move e); }
        }
        return Err(__io_error(IoErrorKind.Other));
    }

    public Result<Void, IoError> close() {
        if this.closed { return Ok(Void()); }
        match this.__flush_write() {
            Err(e): { return Err(move e); }
            Ok(_): { }
        }
        match __close_handle(this.handle) {
            Err(e): { return Err(move e); }
            Ok(_): { }
        }
        this.closed = true;
        this.rpos = 0;
        this.rlimit = 0;
        return Ok(Void());
    }

    public ~File() {
        if not this.closed {
            this.__flush_best_effort();
            // SAFETY: the destructor owns the handle; errors cannot be reported here.
            unsafe { __os_close(this.handle); }
            this.closed = true;
        }
    }

    public Result<Option<isize>, IoError> read(byte[] buffer, isize offset, isize count) {
        if offset < 0 or count < 0 or offset > buffer.length() or
           count > buffer.length() - offset {
            throw IndexException();
        }
        if this.closed { throw InvalidOperationException(); }
        if not this.readable { throw InvalidOperationException(); }
        if count == 0 { return Ok(Some(0)); }
        if this.wlen > 0 {
            match this.__flush_write() {
                Err(e): { return Err(move e); }
                Ok(_): { }
            }
        }
        if this.rbuf == null {
            // Unbuffered: one OS read directly into the caller's buffer.
            Result<isize, IoError> got = Ok(0);
            // SAFETY: buffer is live and offset+count is in bounds.
            unsafe { got = __read_handle(this.handle, buffer.ptr() + offset, count); }
            match got {
                Ok(n): {
                    if n == 0 { return Ok(Option<isize>()); }
                    return Ok(Some(n));
                }
                Err(e): { return Err(move e); }
            }
        }
        if this.rpos >= this.rlimit {
            if count >= this.rbuf.length() {
                // Large read with an empty buffer: bypass the buffer.
                Result<isize, IoError> got = Ok(0);
                // SAFETY: buffer is live and offset+count is in bounds.
                unsafe { got = __read_handle(this.handle, buffer.ptr() + offset, count); }
                match got {
                    Ok(n): {
                        if n == 0 { return Ok(Option<isize>()); }
                        return Ok(Some(n));
                    }
                    Err(e): { return Err(move e); }
                }
            }
            Result<isize, IoError> fill = Ok(0);
            // SAFETY: rbuf is live with rbuf.length() writable bytes.
            unsafe { fill = __read_handle(this.handle, this.rbuf.ptr(), this.rbuf.length()); }
            match fill {
                Ok(n): {
                    if n == 0 { return Ok(Option<isize>()); }
                    this.rpos = 0;
                    this.rlimit = n;
                }
                Err(e): { return Err(move e); }
            }
        }
        isize available = this.rlimit - this.rpos;
        isize n = count;
        if n > available { n = available; }
        isize i = 0;
        while i < n {
            buffer[offset + i] = this.rbuf[this.rpos + i];
            i += 1;
        }
        this.rpos += n;
        return Ok(Some(n));
    }

    public Result<Option<String>, IoError> read_line() {
        if this.closed { throw InvalidOperationException(); }
        if not this.readable { throw InvalidOperationException(); }
        if this.wlen > 0 {
            match this.__flush_write() {
                Err(e): { return Err(move e); }
                Ok(_): { }
            }
        }
        GrowableBuffer<byte> line = GrowableBuffer<byte>();
        if this.rbuf == null {
            // Unbuffered: one byte at a time through read().
            byte[] one = new byte[1];
            while true {
                match this.read(one, 0, 1) {
                    Ok(Some(n)): {
                        byte value = one[0];
                        if value == 10 {
                            if line.length() > 0 {
                                match line.last() {
                                    Some(last): {
                                        if last == 13 { line.truncate(line.length() - 1); }
                                    }
                                    None: { }
                                }
                            }
                            return __line_string(line.to_array());
                        }
                        line.push_back(value);
                    }
                    Ok(None): {
                        if line.length() == 0 { return Ok(Option<String>()); }
                        return __line_string(line.to_array());
                    }
                    Err(e): { return Err(move e); }
                }
            }
        }
        while true {
            if this.rpos >= this.rlimit {
                Result<isize, IoError> fill = Ok(0);
                // SAFETY: rbuf is live with rbuf.length() writable bytes.
                unsafe {
                    fill = __read_handle(this.handle, this.rbuf.ptr(), this.rbuf.length());
                }
                match fill {
                    Ok(n): {
                        if n == 0 {
                            if line.length() == 0 { return Ok(Option<String>()); }
                            return __line_string(line.to_array());
                        }
                        this.rpos = 0;
                        this.rlimit = n;
                    }
                    Err(e): { return Err(move e); }
                }
            }
            isize start = this.rpos;
            isize i = start;
            while i < this.rlimit and this.rbuf[i] != 10 { i += 1; }
            if i >= this.rlimit {
                isize chunk = this.rlimit - start;
                if chunk > 0 {
                    // SAFETY: start..rlimit lies inside rbuf and holds chunk readable bytes.
                    unsafe { line.append_pod(this.rbuf.ptr() + start, chunk); }
                }
                this.rpos = this.rlimit;
                continue;
            }
            isize chunk = i - start;
            if chunk > 0 {
                // SAFETY: start..i lies inside rbuf and holds chunk readable bytes.
                unsafe { line.append_pod(this.rbuf.ptr() + start, chunk); }
            }
            this.rpos = i + 1;
            if line.length() > 0 {
                match line.last() {
                    Some(last): {
                        if last == 13 { line.truncate(line.length() - 1); }
                    }
                    None: { }
                }
            }
            return __line_string(line.to_array());
        }
        return Ok(Option<String>());
    }

    public Result<isize, IoError> write(const byte[] buffer, isize offset, isize count) {
        if offset < 0 or count < 0 or offset > buffer.length() or
           count > buffer.length() - offset {
            throw IndexException();
        }
        if this.closed { throw InvalidOperationException(); }
        if not this.writable { throw InvalidOperationException(); }
        if count == 0 { return Ok(0); }
        match this.__drop_read_ahead() {
            Err(e): { return Err(move e); }
            Ok(_): { }
        }
        if this.wbuf == null {
            if this.append {
                match __seek_handle(this.handle, 0, SeekWhence.End) {
                    Err(e): { return Err(move e); }
                    Ok(_): { }
                }
            }
            Result<isize, IoError> wrote = Ok(0);
            // SAFETY: buffer is live and offset+count is in bounds.
            unsafe { wrote = __write_handle(this.handle, buffer.ptr() + offset, count); }
            return wrote;
        }
        if this.wlen == 0 and count >= this.wbuf.length() {
            if this.append {
                match __seek_handle(this.handle, 0, SeekWhence.End) {
                    Err(e): { return Err(move e); }
                    Ok(_): { }
                }
            }
            Result<isize, IoError> wrote = Ok(0);
            // SAFETY: buffer is live and offset+count is in bounds.
            unsafe { wrote = __write_handle(this.handle, buffer.ptr() + offset, count); }
            return wrote;
        }
        if this.wlen + count <= this.wbuf.length() {
            isize i = 0;
            while i < count {
                this.wbuf[this.wlen + i] = buffer[offset + i];
                i += 1;
            }
            this.wlen += count;
            return Ok(count);
        }
        match this.__flush_write() {
            Err(e): { return Err(move e); }
            Ok(_): { }
        }
        if count >= this.wbuf.length() {
            if this.append {
                match __seek_handle(this.handle, 0, SeekWhence.End) {
                    Err(e): { return Err(move e); }
                    Ok(_): { }
                }
            }
            Result<isize, IoError> wrote = Ok(0);
            // SAFETY: buffer is live and offset+count is in bounds.
            unsafe { wrote = __write_handle(this.handle, buffer.ptr() + offset, count); }
            return wrote;
        }
        isize i = 0;
        while i < count {
            this.wbuf[i] = buffer[offset + i];
            i += 1;
        }
        this.wlen = count;
        return Ok(count);
    }

    public Result<Void, IoError> flush() {
        if this.closed { throw InvalidOperationException(); }
        return this.__flush_write();
    }

    public Result<isize, IoError> seek(isize offset, SeekWhence whence) {
        if this.closed { throw InvalidOperationException(); }
        if this.wlen > 0 {
            match this.__flush_write() {
                Err(e): { return Err(move e); }
                Ok(_): { }
            }
        }
        isize logical = 0;
        isize saved_os_position = 0;
        match __seek_handle(this.handle, 0, SeekWhence.Current) {
            Ok(raw): {
                saved_os_position = raw;
                isize unread = this.rlimit - this.rpos;
                logical = raw - unread;
            }
            Err(e): { return Err(move e); }
        }
        isize base = 0;
        bool moved_to_end = false;
        match whence {
            SeekWhence.Start: { base = 0; }
            SeekWhence.Current: { base = logical; }
            SeekWhence.End: {
                match __seek_handle(this.handle, 0, SeekWhence.End) {
                    Ok(end): {
                        base = end;
                        moved_to_end = true;
                    }
                    Err(e): { return Err(move e); }
                }
            }
        }
        match __checked_seek_position(base, offset) {
            Some(target): {
                if target < 0 {
                    if moved_to_end {
                        match __seek_handle(this.handle, saved_os_position, SeekWhence.Start) {
                            Ok(_): { }
                            Err(_): { }
                        }
                    }
                    return Err(__io_error(IoErrorKind.InvalidInput));
                }
                match __seek_handle(this.handle, target, SeekWhence.Start) {
                    Ok(pos): {
                        this.rpos = 0;
                        this.rlimit = 0;
                        return Ok(pos);
                    }
                    Err(e): {
                        if moved_to_end {
                            match __seek_handle(this.handle, saved_os_position, SeekWhence.Start) {
                                Ok(_): { }
                                Err(_): { }
                            }
                        }
                        return Err(move e);
                    }
                }
                return Err(__io_error(IoErrorKind.Other));
            }
            None: {
                if moved_to_end {
                    match __seek_handle(this.handle, saved_os_position, SeekWhence.Start) {
                        Ok(_): { }
                        Err(_): { }
                    }
                }
                return Err(__io_error(IoErrorKind.InvalidInput));
            }
        }
        return Err(__io_error(IoErrorKind.Other));
    }

    public Result<isize, IoError> tell() {
        if this.closed { throw InvalidOperationException(); }
        if this.append and this.wlen > 0 {
            // Buffered append data lands at the file end, not at the current OS position.
            match __seek_handle(this.handle, 0, SeekWhence.End) {
                Ok(end): { return Ok(end + this.wlen); }
                Err(e): { return Err(move e); }
            }
            return Err(__io_error(IoErrorKind.Other));
        }
        match __seek_handle(this.handle, 0, SeekWhence.Current) {
            Ok(raw): {
                isize unread = this.rlimit - this.rpos;
                return Ok(raw - unread + this.wlen);
            }
            Err(e): { return Err(move e); }
        }
        return Err(__io_error(IoErrorKind.Other));
    }
}
