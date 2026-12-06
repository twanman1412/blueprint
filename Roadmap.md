# BluePrint Language Roadmap

This roadmap outlines the iterative development of the BluePrint programming language compiler. Each version builds only on features from earlier versions. The design decisions behind the items are recorded in [DesignReview.md](DesignReview.md) (D-numbers and P-numbers below refer to it).

## Phase 1: Foundation & Type System (v0.x)
*Goal: Establish the runtime behavior, type system, and basic execution flow.*

### v0.0.0: The Bare Essentials
- [x] **Primitive Types:** Support for core types `i32`, `f64`, `bool`, `char`.
- [x] **Variables:** Declaration and assignment logic.
- [x] **Arithmetic:** Basic operators (`+`, `-`, `*`, `/`, `%`) and precedence logic.
- [x] **Logic:** Boolean operators (`&&`, `||`, `!`) and comparison (`==`, `!=`, `<`, `>`).
- [x] **Control Flow:** `if`, `else`, and `while` loop structures.
- [x] **Entry Point:** Logic to identify and execute `Application.main`.

### v0.1.0: Extended Type System
- [x] **Full Primitive Suite:** Implementation of `i8`-`i64`, `u8`-`u64`, and `f32`.
- [x] **Fractional Types:** Native support for `fr32` and `fr64` (numerator/denominator logic) and their arithmetic promotion rules.
- [x] **Strings:** Implementation of the `str` type and string literals.
- [x] **Arrays:** Fixed-size array syntax (`T[]`), initialization literals, and index access.
- [ ] **Control Flow II:** `do-while`, C-style `for`, range `for (u32 i : 0..n)` / `0..=n` over integers, for-each over arrays, and `switch` (integer/`char`/`str` constants, C fall-through). Ranges are generalized to `Range<T>` / `Iterable` in v2.0.
- [ ] **Precedence Table:** Parse with the precedence and associativity table in `syntax.md` (bitwise above comparisons, non-associative comparisons, `??` above comparisons). Assignment is a statement, not an expression.
- [ ] **Integer Semantics (D1):** Overflow, division by zero and `MIN / -1` are checked and abort with a message (they become contract violations in v1.5). `/` truncates toward zero; `%` takes the sign of the dividend.
- [ ] **Bitwise Operators (D12):** `&`, `|`, `^`, `~`, `<<`, `>>` on integers (shift amount checked against the bit width), and non-short-circuit `&`, `|`, `^` on `bool`.
- [ ] **Conversion Rules:** Only lossless widening is implicit (`i32` to `i64`, `u8` to `i16`, ...). Narrowing needs an explicit, range-checked cast `(i8) x`. This replaces the current implicit narrowing (`i8 x = someI16;`).
- [ ] **Mixed Operands:** Widen one operand to the other's type when lossless, otherwise report an error. Comparisons work exactly between all integer types. An untyped constant operand takes the other operand's type if it fits (P7).
- [ ] **Constant Expressions (D4):** Expressions of literals only are evaluated exactly (as rationals) and converted to the expected type, which must represent the value (`i32 x = 7/2;` is an error). Without an expected type: `i32` (then `i64`, `u64`), `fr64` for non-integer constants, `f64` for decimal literals. No literal suffixes; add hexadecimal (`0xFF`) and binary (`0b1010`) literals.
- [ ] **Characters and Strings II (D11):** `char` is a 32-bit Unicode scalar value (`'\u{1F600}'`). `str` is its own immutable type (not `char[]`), stored as UTF-8 with an ASCII flag; `length` and `s[i]` count code points. `+` concatenates `str` with primitive values.
- [ ] **Array Creation (D7):** `new T[n]` for types with a zero value (numbers, `bool`, `char`), and the fill form `new T[n](value)`.
- [ ] **Logger:** Rename the built-in `Defaultlogger.logln` to `DefaultLogger.log` (plus `debug`, `warn`, `error`), accepting any primitive value as well as `str` (generalized to `Printable` in v3.0).

### v0.2.0: Object-Oriented Core
- [ ] **Classes:** Syntax for `class`, fields (with initializers and multi-declarators), and methods.
- [ ] **Static Members:** `static` methods and fields; entry point `public static void main(str[] args)`.
- [ ] **Constructors:** Object initialization logic and memory allocation; non-null fields must be assigned by the end of every constructor.
- [ ] **Visibility:** Access modifiers (`public`, `private`, `protected`); members without a modifier are `private` (P22).
- [ ] **References:** `this` keyword and reference handling.
- [ ] **Inheritance:** Single class inheritance with the superclass first in the `:` list (P1), implicit `Object` root class (P2), `super(...)` calls, and `abstract` classes (no abstract methods, P3).
- [ ] **Virtual Dispatch:** All instance methods are virtual; `final` methods and classes (P4).
- [ ] **Overloading:** Several methods with one name; exact match, then one lossless widening per argument, otherwise an ambiguity error (P6). No default parameters, named arguments or varargs (P5).
- [ ] **Reference Equality:** `==` on objects compares identity (`Object`'s `Eq<self>`); `typeName()`.

### v0.3.0: Memory & Safety
- [ ] **Reference Counting:** Atomic retain/release, with immediate destruction at count zero; fields are released in reverse declaration order.
- [ ] **Destructors:** `~Name()` syntax in classes, automatic invocation, subclass-before-superclass order.
- [ ] **Explicit Destructor Calls (D17):** `obj.~Name()` runs the destructor once; objects of classes with a destructor carry a "destroyed" flag, and later method calls abort (a contract violation from v1.1).
- [ ] **Cycle Collector:** Background reclamation of unreachable reference cycles; `WeakReference<T>`.
- [ ] **Null Safety:** Non-null by default; nullable types (`T?`), narrowing of locals, parameters and `final` fields after null tests, lifted `==` on nullable values, safe navigation (`?.`) and fallback (`??`) (P15).
- [ ] **Casting:** `instanceof` checks, safe casting (`as`), checked downcasts and `(T)` on a `T?` value; a failed cast aborts (P16).

### v0.4.0: Generics & Inference
- [ ] **Generics:** Type parameter syntax (`<T>`) for classes, compiled by monomorphization (P19).
- [ ] **Generic Methods:** Type parameters at the method level, with type-argument inference from the arguments.
- [ ] **Generic Arrays:** `T[]`, `new T?[n]` and the fill form for type parameters; arrays and generics are invariant; nullable type arguments (`List<str?>`).
- [ ] **Inference:** `var` for local variable type deduction, and `new ArrayList<>()`.

---

## Phase 2: The BluePrint Layer (v1.x)
*Goal: Implement the unique specification and contract features of the language.*

### v1.0.0: Blueprint Architecture
- [ ] **Blueprint Definition:** Syntax for defining `blueprint` (methods only, no fields; blueprints never list `Object`).
- [ ] **Implementation:** Logic for classes to implement blueprints; a class that leaves a blueprint method unimplemented must be `abstract`.
- [ ] **Multiple Inheritance:** Implementing several blueprints, and blueprint inheritance (`blueprint B : A`); a shared ancestor reached along two paths is one blueprint.
- [ ] **Bounded Generics:** Bounds on type parameters, several bounds joined with `&` (`<T : Ord<self> & Serializable>`, D9).
- [ ] **Static Requirements:** `static` blueprint methods, callable through a class or a bounded type parameter (`T.parse(s)`), never through a blueprint name (P26).

### v1.1.0: Contracts - Preconditions
- [ ] **Pure Methods:** `pure` modifier (explicit, part of the API) with static purity checking; inferred purity for constructors; no objects with destructors in pure code; overrides of pure methods stay pure (P9). Moved here from v1.3: contracts call methods from the start.
- [ ] **What Contracts Reference (D5):** Parameters, `this`, and pure methods of the blueprint, its ancestors and the parameter types.
- [ ] **Requires Clause:** Parser and runtime injector for `requires` checks, on every call including recursive ones (P11). Until v2.1 a violation prints a message and aborts.
- [ ] **Input Spec:** Syntax for `input:` parameter definitions within blueprints.
- [ ] **Implication Operators:** `==>` and `<==>` as ordinary `bool` operators (P24).
- [ ] **Default Values:** `default` guards (e.g. `default: n == 0 ==> 0`), evaluated after `requires`, to bypass the implementation; the first top-level `==>` separates condition and value (P24).
- [ ] **Combined Contracts (D6):** A method specified by several blueprints (or refined by a sub-blueprint) gets `req_A && req_B`; the violation message names the blueprint the failing clause came from.
- [ ] **Constructor Specs (D15):** `public new(params) { input: ...; requires: ...; }` in blueprints; implementing classes must have the matching constructor, with the `requires` injected.
- [ ] **Proven Violations (D3):** Compile errors only for violations proven by constant folding and simple interval reasoning: unreachable defaults, constant arguments that break `requires`.

### v1.2.0: Contracts - Postconditions
- [ ] **Ensures Clause:** Parser and runtime injector for `ensures` checks, applied to default values as well as implementation results; combined as `ens_A && ens_B` (D6).
- [ ] **Output Spec:** Syntax for `output:` return definitions; an omitted `output` means `void` (P23).
- [ ] **Return Values:** Access to the return value within the contract (using the method name).
- [ ] **Old Values:** `old(e)`, evaluated on entry and kept for the postcondition; references are kept, not copied; only in `ensures` (P12).
- [ ] **Constructor Postconditions:** `ensures` of constructor specs, checked at constructor exit (D15).

### v1.3.0: Advanced Specifications
- [ ] **Invariants:** Blueprint `invariant` clauses, checked at the end of every constructor and before/after calls from outside the object, not on calls through `this` (P11).
- [ ] **Quantifiers (D13):** `forall` / `exists` over ranges (`forall i in 0..n ==> P`) and collections (`forall x in xs ==> P`), with loop generation for runtime checks. Unbounded `forall x: T ==> P` as a law: never checked at runtime, listed by `--debug-contracts`.
- [ ] **Overloading:** Explicit `overload` set definition in blueprints and mapping to implementation methods.

### v1.4.0: Module System
*Moved forward from v3.0: the standard library and scoped instances depend on imports.*
- [ ] **Imports:** `import path.Name;` and `import [A, B] from bundle x.y;` for any exported blueprint, class or instance.
- [ ] **Whole-Program Compilation (P20):** All sources, dependencies and the standard library are compiled together; import cycles are allowed.
- [ ] **Exports (P21):** `export` declarations and `export { ... }` blocks decide what a file exposes; unexported names are file-private (except for a `.bp` file and its matching `.bpf`).
- [ ] **File Separation:** Handling of definition files (`.bpf`) vs implementation files (`.bp`).
- [ ] **Bundles:** Manifest parsing (name, version, dependencies; no export list); implicit `std.core`.

### v1.5.0: Operation Blueprints
- [ ] **`self` Type:** `self` keyword in blueprints, classes and `implement` blocks.
- [ ] **Pure Operations:** All operation methods except `indexSet` are `pure`; operator implementations are checked for purity.
- [ ] **Operator Desugaring:** Rewrite operators to `SumL`/`SumR`-style static calls with left-first resolution; derived operators (`!=`, `<`, `+=`, `++`) with single evaluation of the target.
- [ ] **Typed Primitives:** Declare primitives, `str` and arrays as real types (`primitive i32 : Sum<self>, ...`) in `std.core`, with operations lowered to LLVM intrinsics and boxing to `Object`.
- [ ] **Arithmetic Contracts (D1, D10):** The v0.1 overflow, division and shift checks become preconditions of the `std.core` operations; NaN comparisons are contract violations; `wrappingAdd`/`wrappingSub`/`wrappingMul` and `truncate<T>()`.
- [ ] **Bitwise Blueprints (D12):** `BitAnd`, `BitOr`, `BitXor`, `Shl`, `Shr`, `BitNot`.
- [ ] **Conversions as Blueprints:** Generalize the v0.1 conversion rules into `Cast<T>` / `Widen<T>` (with the round-trip contract), so user classes can declare conversions; several `cast` methods per type, never called by name (P8).
- [ ] **Conditional Implementations:** `when` clauses in headers (e.g. `T[] : Ord<self> when T : Ord<T>`).
- [ ] **Type Tests:** `T implements B` (compile-time, narrowing) and `instanceof` on blueprints and boxed primitives; type tests in contracts.
- [ ] **Scoped Instances:** `implement ... for` blocks, instance import/export, and coherence checking.
- [ ] **Operation Bounds:** Generic bounds such as `T : Sum<self>`, satisfied when the operation resolves (including widening of the other operand), with the instance chosen at the call site. Scoped instances only satisfy bounds of generic methods, never type parameters of generic classes or blueprints (D8).

---

## Phase 3: Functional & Async Features (v2.x)
*Goal: Modernize the language with functional paradigms and concurrency.*

### v2.0.0: Functional Constructs
- [ ] **Lambdas:** Syntax for anonymous functions `(x) => x * x`, with typed and untyped parameters.
- [ ] **Function Types:** First-class function type signatures (e.g., `Function<T, U>`), including operations as values (`i32.sumL`), and `pure Function<...>` for function values called in contracts (P10).
- [ ] **Closures:** Variable capture logic for lambdas.
- [ ] **Pattern Matching:** `match` with type patterns and constant patterns, no fall-through, `default` required unless the subject is `bool` (P27).
- [ ] **Iteration (P18):** `Iterable<T>` / `Iterator<T>` in `std.core`, driving for-each loops and quantifiers; `Range<T>` for `T : Step & Ord<self>`.

### v2.1.0: Error Handling
- [ ] **Exception System:** `try`, `catch`, `finally` blocks; contract violations become catchable `BluePrintException`s.
- [ ] **Throws Specification (D14):** `throws` clause in blueprints, checked at blueprint implementations; blueprintless methods get an inferred throw set; combined blueprints allow only exceptions all of them list.
- [ ] **Exceptional Postconditions:** `ensures: (throws E) ==> P`, checked only when `E` escapes; other `ensures` only on normal return (P13).
- [ ] **Try-With-Resources (P17):** `AutoCloseable` in `std.core`; `close()` in reverse order, suppressed exceptions.
- [ ] **Destructor Rule:** A destructor whose inferred throw set is not empty is a compile error.

### v2.2.0: Concurrency (D16)
- [ ] **Async/Await:** State machine generation for `async` methods; calls start eagerly on a work-stealing thread pool; unawaited failures go to the unhandled-error handler.
- [ ] **Future Type:** `Future<T>` in `std.core`, with `get()`, `isDone()`, `Future.all`, `Future.delay` and `Future.completed`.
- [ ] **Async Contracts (P14):** `requires` at the call; `ensures` against the completed value, failing the future.
- [ ] **Synchronization:** `synchronized` (reentrant object lock, contract checks inside the lock) and `lockfree` methods, checked against synchronized blueprint contracts; `volatile` fields.
- [ ] **Threads:** `Runnable` in `std.core`, `Thread` in `std.concurrent`.
- [ ] **Library Types:** `Channel<T>`, `BufferedChannel<T>`, `UnbufferedChannel<T>` with async `send`/`receive`; `AtomicInteger` and `AtomicReference<T>` classes (P30); `Mutex`/`Condition`.

---

## Phase 4: Ecosystem (v3.x)
*Goal: A complete standard library and production-quality tooling.*

### v3.0.0: Standard Library
- [ ] **Core:** `Object`, `Printable`, `Hashable`, `Clonable`, `Logger` / `DefaultLogger` taking `Printable` (P29), numeric constants (`MAX_VALUE`, `NaN`), numeric parsing, `char` helpers.
- [ ] **Collections:** `Collection`, `List` (with `filter`, `map`, `reduce`, `sortBy`, `ArrayList.of(T[])`), `Set`, `Map` and their implementations, with operations (`+`, `[]`).
- [ ] **I/O, Text, Math, Time:** `FileSystem` / `NativeFileSystem` / `Files`, text formatting, `MathFunctions` / `Math`, `DateTime`.
- [ ] **Migration:** Bring the `stdlib/` `.bpf` files in line with the current design (remove `String`, `Equatable` and `Comparable` in favour of `str`, `Eq` and `Ord`).

### v3.1.0: Compilation Polish
- [ ] **Contract Modes (D2):** `--contracts=on|off` and `--debug-contracts`. `off` removes all runtime checks, built-in ones included (undefined behaviour on violation); `default` clauses always run.
- [ ] **Static Analysis (D3):** An SMT solver (Z3) finds counterexamples (proven violations become compile errors) and proves checks redundant (removing them). It never rejects a program that isn't proven wrong.
- [ ] **Diagnostics:** Final format of compile-time and runtime contract violation messages.
