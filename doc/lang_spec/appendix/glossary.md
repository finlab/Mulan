# Glossary

Status: draft  
Purpose: fixed terminology shared by the Chinese draft and the English translation. For the first occurrence of an English term, this table is authoritative; the English translation MUST NOT vary terms arbitrarily.
| 中文 | English | Definition / Notes |
|---|---|---|
| 单元 | unit | One `.mu` file; full name = path relative to the search root; unit header is optional, and if the name is written it MUST equal the file stem |
| 使用 | use | Import another unit; `use a.b [as x];` (optional alias, see S15.3.R02.10/S15.3.R03) |
| unit 别名 | unit alias | The qualifier name `x` bound in the current unit by `use a.b as x;`; used only as a qualifier prefix, not exported, not transitive |
| unit 限定前缀 | unit qualifier | A unit reference written before a declaration path: full name, a contiguous trailing segment of the full name, or the current unit's alias; candidates MUST be strictly unique (S15.3.R03) |
| `struct` | struct | Value type: inline storage, value semantics, C ABI capable |
| `class` | class | Reference type: handle + heap, identity, non-atomic RC by default, weak |
| `shared class` | shared class | Opt-in declaration form of class: atomic RC + fixed gate slot; no mutex is allocated without `lock`; declaration does not automatically make it shareable |
| `const class` / `const struct` | const class/struct | Declaration-level read-only type: public instance fields/methods are const, instance fields are read-only after construction; construction/lifecycle may write `this`; see 11 S11.4.R03 |
| `is_const(T)` | is-const predicate | Declaration-level predicate: whether T is declared as `const class/struct`; shallow semantics, does not imply deep immutability/sendable/shareable/thread safety |
| 原子引用计数 | atomic reference counting (ARC) | Strong count of `shared class` uses atomic RMW (weak references are not provided in this round); only guarantees handle lifetime safety across tasks |
| gate 槽 | gate slot | Hidden `gate*` in the `shared class` object header (8 bytes, zero-initialized); the runtime gate is allocated only on the first `lock` |
| `lock{}` | lock block | Implicit lock statement inside a shared class instance method; locks only `this`, reentrant per task |
| `shareable` | shareable | Full mutable sharing capability: fields/methods satisfy 08 S08.3.R05; if not satisfied, no error is reported—it simply degrades |
| `const_shareable` | const-shareable | Cross-task capability of a `const C` view: const methods read only `const` fields (or the class is already shareable) |
| ARC-only | ARC-only | A shared class object that has only atomic RC and is neither shareable nor const_shareable; usable only within a single task |
| 存储模式 | storage mode | value (`struct`) or reference (`class`); belongs to the type |
| 提升方法 | promoted method | After a `promote` declaration, a **field type's** public instance method callable directly on the wrapper; only adds a call surface—it is not a method of the wrapper, does not change layout/ABI, does not participate in conformance/itable; semantically it is desugaring of `w.f.m(...)` (03 S03.2.R03) |
| 提升字段 | promoted field | Field access surface brought by `promote all f` or a whitelist; `w.x` is equivalent to `w.f.x`; not a field of the wrapper, does not change layout/`sizeof`/`offsetof` |
| 展平成员 | flattened member | A view in which a member of an anonymous union appears under the outer aggregate's name (03 S03.4.R05); distinct from `promote`'s promoted method/field: the former comes from an anonymous union, the latter from an explicit `promote` declaration |
| 公开 | public | Default member visibility; visible across units; top-level public = visible outside the library |
| 私有 | private | Member: declaring type only (type-private); top-level: declaring unit only (unit-private, explicit narrowing) |
| 内部 | internal | Top-level declaration visibility (default): visible within the same library (top-level directory under the search root); there is no member-level internal |
| 受保护 | protected | Removed in 0.1; there is no class inheritance, members are only public/private |
| `nocopy` | nocopy | struct only: forbids copying/waives copy hooks, moving still allowed |
| `nomove` | nomove | struct only: forbids moving/waives move hooks, copying still allowed |
| 值语义 | value semantics | Independent behavior after copying; a shared read-only representation may exist |
| 引用语义 | reference semantics | Copying the handle; multiple references observe the same object |
| 身份 | identity | Whether two references point to the same object; class `==` defaults to identity equality |
| 接口 | interface | Nominal contract; types satisfy it by implementing it |
| 动态接口类型 | dynamic interface type | `dynamic I`; stores at run time the type that implements the interface (syntax see 09) |
| 动态接口值 | dynamic interface value | A value that can hold an interface implementation at run time; provided by class or explicit conversion, does not implicitly box a struct |
| 静态满足 | static conformance | A struct satisfies an interface at compile time, producing no interface value |
| 接口继承 | interface inheritance | `interface J : I`; J's method set includes I's |
| 默认方法 | default method | A method inside an interface that has a method body |
| 动态能力 | dynamic-capable | The property of interface members that allows them to enter the `dynamic I` itable; judged per member |
| 可动态分派成员 | dispatchable member | A method callable through `dynamic I`; the signature does not contain `Self`, and the default body does not depend on the implementer |
| 仅静态成员 | static-only member | A method that does not enter the itable and can only be called through a concrete type |
| 实现者类型 | implementing type / `Self` | The final implementing type that `Self` refers to inside an interface |
| 追溯 conformance | retroactive conformance | Declaration form `extend D with I1, I2;`; only declares the satisfaction relationship, does not add methods |
| 扩展方法 | extension method | Statically resolved method declared through `extend D { ... }`; not a member of `D` |
| 编译时谓词 | compile-time predicate | `copyable(T)` / `has_default(T)` / `is_pod(T)` etc., used in constraints and `#if` |
| 证据 | evidence | Visible declarations the compiler uses to prove conformance/extensions are usable |
| 签名闭包 | signature closure | Type-level declarations directly referenced by a unit's public signature |
| 有效可见性 | effective visibility | The final visibility level of a declaration/signature when used across units |
| 目标类型 | target type | The target type of `extend` |
| 继承 | inheritance | Class inheritance is not supported in 0.1; interface supertraits are still allowed; structs do not participate in inheritance |
| 实现继承 | implementation inheritance | Not provided in 0.1; a class can only implement interfaces |
| `final` | final | Used only for interface method `final override` (makes the method non-virtual from that sub-interface onward); class methods have no final/override (no class inheritance) |
| `sealed` | sealed | Used only for interfaces: implementers/direct sub-interfaces MUST be in the same library; the compiler enumerates them, no `permits` is written; serves match exhaustiveness |
| `open` | open | Used only for interfaces: allows cross-library implementation; no exhaustiveness guarantee |
| `virtual` | virtual | Used only for interface methods: bodyless methods are virtual by default; default methods with a body MUST be explicitly `virtual` to be overridable; class methods have no virtual (no class inheritance) |
| `override` | override | Used only for interface methods overriding a virtual parent method (`final override` seals it); an implementing type implements a bodyless method with a same-signature member; class methods have no override |
| `protected` | protected | Removed in 0.1; there are no subclasses |
| 库 | library | A top-level directory under the search root; the boundary for `internal` visibility and `sealed`; enumeration scope is the unit closure of this compilation |
| unit gate | unit visibility | `public unit` (cross-library) / `internal unit` (same library, default) / `private unit` (this unit only); only restricts external entry, does not change declaration defaults |
| 值类型 | value type | Mainly refers to `struct` in this spec; also includes scalar/pointer/enum/union/static array/variant and other inline value-storage types; `T()` default value rules see 07 S07.3.R03 |
| 数组字面量 | array literal | `[...]`: a static array expression with its own type (default `T[N]`), supports range fill and adaptation to an expected array/view (02 S02.2.R09) |
| 聚合初始化 | aggregate initialization | `{...}`: has no type of its own, used only for struct/union; positional/named, nested, anonymous union flattened-name rules see 03/04/07 |
| 默认初始化器 | default member initializer | `= expr` allowed only on const fields; priority: explicit > default initializer > `Field()` default value |
| `implicit` 转换构造 | implicit conversion constructor | Hard keyword `implicit T(S s)` / `implicit T(const ref S s)`; struct single-parameter constructor opt-in for user implicit conversion (00 Decision 111, 07 S07.2.R08) |
| `Elements<T>` | elements view | Compiler built-in read-only borrowed list view `{ptr,len}`; supports for-in / `length()` / read-only `[]`; implicit view conversion from array/literal (02 S02.2.R10, 00 Decision 112) |
| lambda 引导 | lambda prefix | All lambda expressions start with the hard keyword `lambda`; `delegate` remains a type keyword (00 Decision 113, 06 S06.4.R03) |
| `const` | const qualifier | cv type qualifier; top-level/low-level; does not change layout/ABI; not `constexpr` |
| const 字段 | const field | Read-only field per instance; cannot be assigned field-by-field after initialization; see 11-const.md |
| const 方法 | const method | `this` is a const view; reads only/calls only const methods; participates in signature/mangling; 0.1 does not support overloading by const (except the `[]` dual view) |
| 静态数组 | static array | `T[N]` C storage; intrinsically satisfies `IConstIndex*`/`IIndex*`; does not decay/does not produce RC |
| 动态数组 | dynamic array | `T[]` RC handle; satisfies `IConstIndex*`/`IIndex*` |
| 引用类型 | reference type | Mainly refers to `class` in this spec |
| 初始化 | initialization | The process of giving an object its initial value |
| 确定初始化 | definite initialization | Static check that an object MUST already be initialized on all paths before being read |
| 复制 | copy | Produces an independent value; for RC handles it may be a retain |
| 移动 | move | Transfers ownership; the source object enters the moved-from state |
| 手动生命周期 | manual lifecycle | Once a struct declares any copy/move ctor, copy/move assignment, or dtor, the user is responsible for the full set of hooks; `nocopy` / `nomove` may waive them |
| copy constructor | copy constructor | `S(const ref S other)`; manual lifecycle hook |
| move constructor | move constructor | `S(move S other)`; manual lifecycle hook |
| 复制/移动赋值 | copy/move assignment | `void operator=(const ref S)` / `void operator=(move S)`; manual lifecycle hook |
| 析构 | drop | Releases an object's resources when its lifetime ends |
| 引用计数 | reference counting (RC) | Manages heaped object lifetime through a count |
| 强引用 | strong reference | A reference that increments RC |
| 弱引用 | weak reference | A reference that does not increment RC and becomes invalid/cleared after the target is destroyed |
| `Box<T>` | box | Standard library type, pure library implementation, no special language handling; heap value with unique ownership, move-only, no RC; the language provides `promote` (03 S03.2.R03), but Box's library API still uses explicit accessors, performs no auto-deref, and does not auto-promote |
| `Rc<T>` | reference-counted pointer | Pure library type; shared ownership, **non-atomic** reference counting; single-threaded |
| `Arc<T>` | atomically reference-counted pointer | Pure library type + `std.atomic` atomics; shared ownership, **atomic** reference counting; cross-thread |
| `Weak<T>` | weak pointer | Pure library, non-owning `Rc<T>` reference; does not extend T's lifetime; `upgrade() -> Option<Rc<T>>`; library API has only explicit accessors (language-level `promote` does not change this), and SHOULD NOT declare `unsafe promote *p`—the target may already be dead (03 S03.2.R03) |
| `WeakArc<T>` | weak Arc pointer | Pure library, non-owning `Arc<T>` reference; atomic weak count; `upgrade() -> Option<Arc<T>>`; library API has only explicit accessors, and likewise SHOULD NOT declare `unsafe promote *p` |
| weak sentinel | weak sentinel | The implicit weak count held by the strong group, ensuring the control block stays alive until the weak count reaches zero |
| 非原子 | non-atomic | Single-threaded RC/value, does not satisfy Send/Shareable |
| `sendable` | sendable | Ownership/destruction can be safely transferred across tasks; class handles are copyable, and on `shared class` `sendable(C)=shareable(C)` |
| 原子 | atomic | RC/value shared across threads |
| 原子操作 | atomic operation | `std.atomic` load/store/fetch/CAS/fence; CPU/LLVM primitives, no OS/CRT dependency |
| CAS | compare-and-swap | Atomic compare-and-swap; on failure the current value is written back to expected |
| 内存序 | memory order | Relaxed/Acquire/Release/AcqRel/SeqCst |
| memory model | memory model | 0.1 adopts the C++/LLVM memory model |
| happens-before | happens-before (HB) | The transitive closure of sequenced-before + synchronizes-with |
| data race | data race | Conflicting access from different tasks, at least one non-atomic, no HB; UB |
| `std.atomic` | atomic unit | Standalone unit: MemoryOrder, atomic primitives, `Atomic<T>` |
| `Atomic<T>` | atomic wrapper | `std.atomic` library type: nocopy movable single-word atomic slot |
| `SpinLock` | spin lock | `std.sync` library type: `std.atomic` CAS state word + `spin_hint()` busy wait; no park, no OS dependency; the only lock in freestanding |
| `std.sync` | synchronization unit | `SpinLock` + `Mutex`/`RwLock`/`Condvar`/`Once`/`Barrier`/`Semaphore`; Mulan library implemented on `std.atomic` + runtime wait/wake hook |
| `std.concurrent` | concurrent containers | `ConcurrentMap`/`ConcurrentSet`/`ConcurrentStack` (sharded/coarse lock; no `ConcurrentQueue`—queues belong to `Channel`; `ConcurrentVector` not done in 0.1) |
| `root task` | root task | The bound task context hosted by the main thread or a `std.thread`/attach thread; main's root task has id 1 (16 S16.6.R03) |
| 等待原语 | address wait/wake | Runtime `muc_rt_wait32`/`muc_rt_wake32`: futex protocol, task park / block threads without a task context; does not establish HB |
| 值类别 | value category | prvalue (value), lvalue (place), ref (borrow); see 02/07 |
| `match` | match | Pattern dispatch; no fallthrough; exhaustiveness check; statements and expressions share arm syntax (block or single statement) |
| `variant` | variant (tagged union) | Value-type tagged union; at least 2 alternatives; active payload copy/move/drop; match dispatch; not C ABI |
| alternative | alternative | A variant branch: name + 0..n payload types |
| `for-in` | for-in | Sequence iteration; value/`ref`/`const ref`/index binding |
| 构造重载 | constructor overloading | Functions/methods/static methods/constructors overload by parameter type and pattern; return type/noexcept do not participate; differing only in return type is a duplicate declaration |
| `delegate` | delegate | Two-word callable value `{code, env}`; captures environment with RC |
| lambda | lambda | An anonymous function introduced by the `lambda` keyword (`lambda [x](...) => ...`); without captures it is a function value, with captures it is a delegate |
| 捕获 | capture | `[x]`/`[ref x]`/`[weak x]`/`[this]`; explicit, MUST NOT capture implicitly |
| `para` | parallel block | Structured parallelism with fixed sections; implicit join, no detached; expression form returns `T[N]` (last value statement) |
| 值语句 | value statement | The last non-`void` expression statement at the top level of a block in expression position, whose value is the block value; a definitely diverging block need not have a value statement; see 05 S05.1.R04/R05 |
| 块值 | block value | The value of the last value statement of a block in expression position (`if` expression branch, `match` expression arm, `para` expression section/body, `unsafe` value block); see 05 S05.1.R04 |
| 确定性分歧 | definitely diverging | A statement/branch/block that necessarily leaves the current evaluation via `return`/`throw`/`break`/`continue` and cannot produce a value normally; a diverging value block does not require a value statement; see 05 S05.1.R05 |
| `if` 表达式 | if expression | Block-style `if cond { ... } else { ... }` (may have `else if`); legal only in local declaration initializers, simple assignment RHS, `return` operands, and the trailing value statement of a value block; see 04 S04.1.R04 |
| `unsafe` 值块 | unsafe value block | The value form of `unsafe { ... }` in whitelisted positions (local declaration initializer / right side of simple assignment `=` / `return` operand); produces a value under the unified block-value rules, `// SAFETY:` unchanged; see 05 S05.6.R02 |
| `para for` | parallel for | One task per element; the value form requires the element to be `sendable & (copyable | movable)`; 0.1 does not provide `para for ref` |
| `Channel<T>` | channel | Library-level concurrent message queue; `T` MUST be sendable, sending by value additionally requires copyable/movable; send→receive establishes HB |
| unit 级全局 | unit-level global | Static state shared across tasks; const+Shareable is safe, mutable/!Shareable access MUST be unsafe |
| task-local | task-local | Per-task state; API not exposed in 0.1; cannot be faked with OS TLS |
| carrier-local | carrier-local | The isolation unit of OS TLS is the carrier; used only inside the runtime, not task-local |
| C TLS | C TLS | Carrier-local state such as `errno`/`locale`; must be read/copied immediately or wrapped at an FFI boundary |
| 消息转移 | message transfer | send copy/moves the value to the channel, the receiver gets unique ownership; one message has one receiver |
| `FiberGroup` | task group | Library-level structured concurrency; spawn/join, cooperative cancellation, explicit error aggregation; destroying without join terminates |
| 协作取消 | cooperative cancellation | Sets a cancellation signal, does not forcibly end/unroll; the task checks it itself and exits |
| disjoint refs | disjoint references | Multiple `ref`s pointing to non-overlapping mutable storage; 0.1 does not provide `para for ref`, parallel partitioning requires explicit library/unsafe guarantees |
| 借用 | borrow | Temporary access that does not own storage; `ref` parameter/return/loop binding/restricted local binding |
| 借用守卫 | borrow guard | An active reference count held by layout-mutable containers/cursors during `for ref`/`const ref`, local ref bindings, or lazy cursor chains; only blocks structural modification (insert/delete, reallocation, slot destruction/moving) and raises `BorrowConflictException`, does not check reads/writes of element values |
| 生命周期 | lifetime | The period during which a value/borrow is valid; 0.1 has no lifetime parameters or a full borrow checker (restricted borrow checking see 06 S06.7) |
| 未定义行为 | undefined behavior (UB) | The language guarantees no result; collected in `appendix/ub.md` |
| 安全失败 | safe failure | A compile-time error, a catchable `Exception`, or an explicit `unsafe` contract; safe code MUST NOT produce UB (`appendix/ub.md`) |
| 实现定义 | implementation-defined | The implementation MUST choose one behavior and document it |
| 未指定 | unspecified | The implementation may choose arbitrarily within the allowed range |
| 可恢复失败 | recoverable failure | Expected failure, expressed with `Result`/`Option` |
| 错误 | error | Generic term for faults/error values; expected failure uses Result/Option, exceptions use Exception |
| `Exception` | exception root | The only preset exception root interface in 0.1; open; both system/runtime and business exceptions implement it; no `Throwable` |
| `Error` | error value (Result) | No longer an exception root/interface; by convention used for the value error type name in `Result<T,E>` (`*Error`) |
| `Error` / `Exception` | value errors / thrown exceptions | The `E` of `Result` is an ordinary value, may be a compact enum/struct/class; the object of `throw` is a `const class` implementing `Exception`; `?` handles only Result/Option |
| `throw` / `try` / `catch` | throw/try/catch | C++ exception model; `throw;` rethrows; no finally; catch need not be exhaustive; class catch matches exactly, interface catch matches implementers |
| `noexcept` | noexcept | Exception specification; an exception escaping → terminate; destructors are implicitly noexcept |
| 终止 | terminate | The termination path for uncaught exceptions / noexcept violations / exceptions crossing the C ABI / destructors throwing |
| 不变量破坏 | invariant violation | 0.1 has no `panic` function/keyword; invariant violation goes through terminate/abort, not as an ordinary recoverable error |
| 中止 | abort | Immediately terminates the process without running stack destructors |
| 结果 | Result | `Result<T,E>`: success value or error value |
| 选项 | Option | `Option<T>`: present or absent |
| 字符串字面量 | string literal | `"..."` / `"""..."""`; runtime type is `String`; in constant expressions it also denotes a string literal constant |
| C 字符串字面量 | C string literal | `c"..."` / `c"""..."""`; type is `const char*`, NUL-terminated |
| 字节字符串字面量 | byte string literal | `b"..."` / `b"""..."""`; type is `const byte[]`, may contain arbitrary bytes |
| `String` | String | Standard library immutable UTF-8 value type; layout defined by `std.core.string` (currently 24-byte SSO); parallel build can cross threads |
| SSO | small string optimization | Inline storage for short strings (currently ≤16 bytes), no heap, no RC |
| 24-byte SSO | 24-byte small-string-optimized String | Current String layout (Decision 136; build 853 changed all storage to `byte`): `{isize meta; unsafe union { byte[16] inline_buf; byte* static_data; StringHeap heap; }}`; short strings inline, long strings owner+data; layout is a library implementation detail |
| 块字符串 | block string | Triple-quoted `"""..."""` multiline string |
| raw 字符串 | raw string | `r"..."` / `r"""..."""`; no escape processing |
| 格式化字符串 | formatted string literal / f-string | `f"..."` / `f"""..."""`; lowered at compile time to a formatting call |
| 格式说明符 | format specifier | The `spec` in f-string `{expr:spec}`; syntax defined by `std.fmt` |
| 传播 | propagation | Returning an error early to the caller through `?` |
| 接口约束 | interface bound | An interface that a generic parameter MUST satisfy |
| 存储模式谓词 | storage-mode predicate | Compile-time predicates such as `is_value(T)`/`is_reference(T)`/`is_class(T)`; 0.1 does not introduce a separate storage-mode constraint atom |
| 单态化 | monomorphization | Generates one instance per type parameter combination |
| 泛型实例 | generic instance | A combination of a generic template and concrete type arguments |
| 方法级泛型 | method-level generic | Type parameters declared by the method itself (`U map<U>(...)`) |
| 泛型类型别名 | generic type alias | Transparent alias of `type Name<T> = TypeExpr;` |
| 编译期常量 | compile-time constant | Generic term: manifest/builtin/enum variant/string literal constant, const generic value parameter, `sizeof`, etc.; evaluated at compile time, may be folded at run time |
| manifest constant | manifest constant | Unit-level user `const` + simple built-in scalar + constant expression; no storage/address |
| builtin constant | builtin constant | `builtin const` bound by the compiler in `std.comptime`; no storage/address |
| target 常量 | target constant | `target_os` / `target_arch` / `target_abi` / `target_pointer_bits` / `target_endianness` / `is_debug_build` / `is_single_threaded` |
| 字符串字面常量 | string literal constant | UTF-8 text value in a constant expression; not a runtime `String`; comparison is by byte order |
| 用户 define | user define | String key-value passed via `--define name=value`; queried via `is_defined` / `get_define_int` / `get_define_string` |
| define 表 | define table | All user defines collected by the compiler; no runtime storage |
| 常量表达式 | constant expression | A restricted expression of compile-time constants; may include string comparison and builtin comptime queries (02 S02.5.R07) |
| const 泛型值参数 | const generic parameter | `N: isize`; the value argument is a compile-time constant |
| 变体 | variant | Tagged sum type; dispatched with `match` |
| 匹配 | match | Dispatch over variant/constant patterns; may be exhaustive |
| 模式 | pattern | The branch pattern of match |
| 编译期 | compile time | Before the program runs; constant evaluation, `#if` |
| 运行时 | run time | During program execution |
| 规范 | normative | Binding rule text |
| 说明性 | informative | Rationale, background, examples; does not constitute a requirement |
| 一致性测试 | conformance test | A test that verifies normative rules |
| 平台后端 | platform backend | Platform-specific implementation exposed through an interface |
| 外部函数接口 | foreign function interface (FFI) | Interoperability with C/other languages |
| C ABI | C ABI | C application binary interface; layout/calling convention |
| `extern` | extern | C ABI import; calling is unsafe; no overloading/mangling |
| 导出 | export | C ABI export; symbols unmangled; exceptions MUST NOT escape |
| C-compatible | C-compatible | Scalars/pointers/fixed arrays/POD struct/union/enum that can cross the C ABI |
| C 函数指针 | C function pointer | Capture-free extern/export signature; delegate/closure do not enter the C ABI |
| exception ABI | exception ABI | Mulan internally uses native C++ EH (Itanium/MSVC) + internal wrapper + manual catch dispatch; no custom unwinder, never crosses C |
| DSO | dynamic shared object | Dynamic library boundary; exceptions propagate only within the same ABI/runtime |
| `packed` / `align(N)` | packed/align | Layout keywords for struct/union; `packed` is a hard keyword, `align` is contextual; bit-fields are not provided |
| `packed_safe(T)` | packed-safe | Whether a packed field type is allowed: scalar/enum/pointer/safe aggregate; RC/class/interface/variant/sync/explicitly aligned types are not allowed |
| `#warning` / `#hint` / `#assert` | compile-time diagnostics | Warnings/hints/compile-time assertions that take effect only when the arm is selected; not a preprocessor |
| 可见性 | visibility | Member: `public`/`private`; top-level: `private`/`internal`/`public` |
| 简单 unit const | simple unit const | Simple built-in scalar + constant expression; compile-time manifest constant, no storage/initialization/cleanup; see 15 S15.7 |
| 复杂 unit const | complex unit const | Unit `const` of a non-simple type—a read-only object; initialized at run time and participates in reverse-order cleanup; not a compile-time constant; see 15 S15.7 |
| 运行时初始化的 unit 对象 | runtime-initialized unit object | Complex unit const and `unsafe` unit variables with runtime initializers; share the initialization/cleanup order of 15 S15.7.R01 |
| 初始化依赖 | initialization dependency | B → A: B MUST complete before A's runtime initialization |
| 隐式依赖 | implicit dependency | An initialization dependency generated/implicitly introduced by the compiler, not coming from `use` in source |
| 入口单元 | entry unit | The unit containing `main`; the starting point of the initialization dependency graph |
| unsafe 单元变量 | unsafe unit variable | Explicitly unsafe unit-level static storage; a bare declaration is zero-initialized with no automatic init/cleanup, with an initializer it is constructed/cleaned up per 15 S15.7.R01 |
| 编译期条件 | `#if` | Selects code by compile-time condition |
| 内建 | builtin | Value/function declarations provided by the compiler; in 0.1 only toolchain-provided units may declare them; does not itself imply unsafe |
| 不安全能力 | unsafe capability | The operation capability provided by an explicit `unsafe` region; forming/storing/comparing/converting a pointer value itself is safe, and only corruption points such as dereference/pointer arithmetic/read-write through a pointer/FFI need it (02 S02.4) |
| Mulan allocator | Mulan allocator | The `mu_alloc` / `mu_realloc` / `mu_free` / `alloc_aligned` / `free_aligned` family of `std.mem`; independent from the C allocator |
| 对象存储分配 | object storage allocation | `std.mem`'s `alloc_object` / `free_object` / `alloc_object_array` / `free_object_array`; raw storage, does not construct |
| `uninit` | — | Removed in 0.1; use `std.mem` object storage / `construct_at` for uninitialized storage |
| C allocator | C allocator | The `malloc` / `calloc` / `realloc` / `free` family of `cstd`; not guaranteed to share a heap with the Mulan allocator |
