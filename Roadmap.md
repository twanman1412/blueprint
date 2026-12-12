# BluePrint Language Roadmap

This roadmap outlines the iterative development of the BluePrint programming language compiler. Each version builds only on features from earlier versions.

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
- [x] **Control Flow II:** `do-while`, C-style `for`, and `switch` (integer/`char`/`str` constants, C fall-through).
- [x] **Range Loops:** `for (u32 i : 0..n)` and `0..=n` over integers, where the range is part of the loop syntax and compiles to a counting loop; it is not a value yet (it becomes a `Range<T>` in v1.6).
- [x] **Array Loops:** `for (i32 x : arr)` over arrays (and `str`, by character), built into the syntax as a counting loop over the indices (it becomes an ordinary `Iterable<T>` loop in v1.6).
- [x] **Precedence Table:** Parse with the precedence and associativity table in `syntax.md` (bitwise above comparisons, non-associative comparisons). Assignment is a statement, not an expression. Operators added later (`??` in v0.3, `==>` / `<==>` in v1.2) take the place the table gives them.
- [x] **Integer Semantics:** Overflow, division by zero and `MIN / -1` are checked and abort with a message (they become contract violations in v1.5). `/` truncates toward zero; `%` takes the sign of the dividend.
- [x] **Bitwise Operators:** `&`, `|`, `^`, `~`, `<<`, `>>` on integers (shift amount checked against the bit width), and non-short-circuit `&`, `|`, `^` on `bool`.
- [x] **Conversion Rules:** Only lossless widening is implicit (`i32` to `i64`, `u8` to `i16`, ...). Narrowing needs an explicit, range-checked cast `(i8) x`. This replaces the current implicit narrowing (`i8 x = someI16;`).
- [x] **Mixed Operands:** Widen one operand to the other's type when lossless, otherwise report an error. Comparisons work exactly between all integer types. An untyped constant operand takes the other operand's type if it fits.
- [x] **Constant Expressions:** Expressions of literals only are evaluated exactly (as rationals) and converted to the expected type, which must represent the value (`i32 x = 7/2;` is an error). Without an expected type: `i32` (then `i64`, `u64`), `fr64` for non-integer constants, `f64` for decimal literals. No literal suffixes; add hexadecimal (`0xFF`) and binary (`0b1010`) literals.
- [x] **Characters and Strings II:** `char` is a 32-bit Unicode scalar value (`'\u{1F600}'`). `str` is its own immutable type (not `char[]`), stored as UTF-8 with an ASCII flag; `length` and `s[i]` count code points. `+` concatenates `str` with primitive values.
- [x] **Array Creation:** `new T[n]` for types with a zero value (numbers, `bool`, `char`), and the fill form `new T[n](value)`.
- [x] **Logger:** Rename the built-in `Defaultlogger.logln` to `DefaultLogger.log` (plus `debug`, `warn`, `error`), accepting any primitive value as well as `str` (generalized to `Printable` in v1.6).

### v0.2.0: Object-Oriented Core
- [x] **Classes:** Syntax for `class`, fields (with initializers and multi-declarators), and methods.
- [x] **Static Members:** `static` methods and fields; entry point `public static void main(str[] args)` in a class that lists `Application` (built in until it becomes a real blueprint in v1.0).
- [x] **Constructors:** Object initialization logic and memory allocation; non-null fields must be assigned by the end of every constructor.
- [x] **Visibility:** Access modifiers (`public`, `private`, `protected`); members without a modifier are `private`.
- [x] **References:** `this` keyword and reference handling.
- [x] **Inheritance:** Single class inheritance with the superclass first in the `:` list, implicit `Object` root class (built in until it moves to `std.core` in v1.1), `super(...)` calls, and `abstract` classes (no abstract methods).
- [x] **Virtual Dispatch:** All instance methods are virtual; `final` methods and classes.
- [x] **Overloading:** Several methods with one name; exact match, then the most specific overload that one lossless widening per argument reaches, otherwise an ambiguity error. No default parameters, named arguments or varargs. Limit until v0.4's static types: overloads with the same number of parameters must all return the same class, or all a primitive type, because the code generator needs a call's result kind before it has typed the arguments.
- [x] **Reference Equality:** `==` on objects compares identity (it becomes `Object`'s `Eq<self>` in v1.5); `typeName()` on objects (primitive values get it with Typed Primitives in v1.5).

### v0.3.0: Memory & Safety
- [x] **Reference Counting:** Atomic retain/release, with immediate destruction at count zero; fields are released in reverse declaration order.
- [x] **Destructors:** `~Name()` syntax in classes, automatic invocation, subclass-before-superclass order.
- [x] **Explicit Destructor Calls:** `obj.~Name()` runs the destructor once; objects of classes with a destructor carry a "destroyed" flag, and later method calls abort (a contract violation from v1.2).
- [x] **Cycle Collector:** Reclamation of unreachable reference cycles by trial deletion, on the program's thread: when enough possible roots are recorded, on `System.collectCycles()`, and when `main` returns.
- [x] **Null Safety:** Non-null by default; nullable types (`T?`), narrowing of locals and parameters after null tests (of `final` fields once they exist), lifted `==` on nullable values, safe navigation (`?.`) and fallback (`??`).
- [x] **Casting:** `instanceof` checks, safe casting (`as`), checked downcasts and `(T)` on a `T?` value; a failed cast aborts.

### v0.4.0: Generics & Inference
- [x] **Generics:** Type parameter syntax (`<T>`) for classes, compiled by monomorphization.
- [x] **Generic Methods:** Type parameters at the method level, with type-argument inference from the arguments.
- [ ] **Generic Arrays:** `T[]`, `new T?[n]` and the fill form for type parameters; arrays and generics are invariant; nullable type arguments (`Box<str?>`).
- [ ] **Inference:** `var` for local variable type deduction, and the diamond form `new Box<>()`.
- [ ] **Static Types:** A type-checking pass that infers the type of every expression, and the type its context expects, before code generation. Overload resolution then uses these inferred argument types instead of generating the arguments first, which lifts the v0.2 limit: overloads with the same number of parameters may return different kinds of results (`Wallet find(i32 id)` next to `i32 find(str name)`).
- [ ] **Weak References:** `WeakReference<T>` for breaking cycles by hand (moved from v0.3: it needs generics).

---

## Phase 2: The BluePrint Layer (v1.x)
*Goal: Implement the unique specification and contract features of the language, then rebuild the primitive types on top of them.*

### v1.0.0: Blueprint Architecture
- [ ] **Blueprint Definition:** Syntax for defining `blueprint` (methods only, no fields; blueprints never list `Object`).
- [ ] **Method Signatures:** `input:` parameter types and `output:` return type (an omitted `output` means `void`), moved from the contract releases: a blueprint method can't be declared without them.
- [ ] **`Application`:** The built-in entry point becomes an ordinary blueprint.
- [ ] **Implementation:** Logic for classes to implement blueprints; a class that leaves a blueprint method unimplemented must be `abstract`.
- [ ] **Multiple Inheritance:** Implementing several blueprints, and blueprint inheritance (`blueprint B : A`); a shared ancestor reached along two paths is one blueprint.
- [ ] **`self` Type:** `self` keyword in blueprints and classes (moved from the operation blueprints: blueprints that refer to their implementing type, like `Clonable`, need it); `implement` blocks follow in v1.5.
- [ ] **Bounded Generics:** Bounds on type parameters, several bounds joined with `&` (`<T : Drawable & Resizable>`); operation bounds like `Ord<self>` follow in v1.5.
- [ ] **Static Requirements:** `static` blueprint methods, callable through a class or a bounded type parameter (`T.parse(s)`), never through a blueprint name.

### v1.1.0: Module System
*Moved forward from v3.0, and ahead of contracts: it only needs classes and blueprints, and everything from v1.5 on is written as `std.core` library code.*
- [ ] **Imports:** `import path.Name;` and `import [A, B] from bundle x.y;` for any exported blueprint or class (instances follow in v1.5).
- [ ] **Whole-Program Compilation:** All sources, dependencies and the standard library are compiled together; import cycles are allowed.
- [ ] **Exports:** `export` declarations and `export { ... }` blocks decide what a file exposes; unexported names are file-private (except for a `.bp` file and its matching `.bpf`).
- [ ] **File Separation:** Handling of definition files (`.bpf`) vs implementation files (`.bp`).
- [ ] **`std.core` Bundle:** The built-ins so far (`Object`, `Application`, `Logger` / `DefaultLogger`) move into a real `std.core` bundle.
- [ ] **Bundles:** Manifest parsing (name, version, dependencies; no export list). A file belongs to the bundle of the nearest `bundle.manifest` in its directory or a parent directory.
- [ ] **Explicit Dependencies:** Nothing is linked in implicitly, not even `std.core`: every bundle lists it in its manifest like any other dependency, and `std.core` itself is built from its own listed sub-bundles. Listing `std.core` makes its names available in every file of the bundle without an import. A standalone file (no manifest above it) must import `std.core` itself, or a bundle that depends on it. Names from any other bundle are always imported per file.

### v1.2.0: Contracts - Preconditions
- [ ] **Pure Methods:** `pure` modifier (explicit, part of the API) with static purity checking; inferred purity for constructors; no objects with destructors in pure code; overrides of pure methods stay pure. Comes first: contracts call methods from the start.
- [ ] **What Contracts Reference:** Parameters, `this`, and pure methods of the blueprint, its ancestors and the parameter types.
- [ ] **Requires Clause:** Parser and runtime injector for `requires` checks, on every call including recursive ones. Until v2.2 a violation prints a message and aborts.
- [ ] **Implication Operators:** `==>` and `<==>` as ordinary `bool` operators.
- [ ] **Default Values:** `default` guards (e.g. `default: n == 0 ==> 0`), evaluated after `requires`, to bypass the implementation; the first top-level `==>` separates condition and value.
- [ ] **Combined Contracts:** A method specified by several blueprints (or refined by a sub-blueprint) gets `req_A && req_B`; the violation message names the blueprint the failing clause came from.
- [ ] **Constructor Specs:** `public new(params) { input: ...; requires: ...; }` in blueprints; implementing classes must have the matching constructor, with the `requires` injected.
- [ ] **Contract Listing:** `--debug-contracts` shows the contracts injected at each call (moved from v3.1: later releases refer to it).
- [ ] **Proven Violations:** Compile errors only for violations proven by constant folding and simple interval reasoning: unreachable defaults, constant arguments that break `requires`.

### v1.3.0: Contracts - Postconditions
- [ ] **Ensures Clause:** Parser and runtime injector for `ensures` checks, applied to default values as well as implementation results; combined as `ens_A && ens_B`.
- [ ] **Return Values:** Access to the return value within the contract (using the method name).
- [ ] **Old Values:** `old(e)`, evaluated on entry and kept for the postcondition; references are kept, not copied; only in `ensures`.
- [ ] **Constructor Postconditions:** `ensures` of constructor specs, checked at constructor exit.

### v1.4.0: Advanced Specifications
- [ ] **Invariants:** Blueprint `invariant` clauses, checked at the end of every constructor and before/after calls from outside the object, not on calls through `this`.
- [ ] **Quantifiers:** `forall` / `exists` over integer bounds (`forall i in 0..n ==> P`, where `0..n` is syntax, as in v0.1 range loops, not yet a `Range` value) and arrays (`forall x in xs ==> P`), with counting loops generated for runtime checks (generalized to any `Iterable` in v1.6). Unbounded `forall x: T ==> P` as a law: never checked at runtime, listed by `--debug-contracts`.
- [ ] **Overloading:** Explicit `overload` set definition in blueprints and mapping to implementation methods.

### v1.5.0: Operation Blueprints
- [ ] **Operation Blueprints:** The `std.core.ops` blueprints (`Sum`, `Sub`, `Mul`, `Div`, `Mod`, `Neg`, `Not`, `Step`, `Eq`, `Ord`, `Index`, `IndexSet`) and their `L`/`R` halves.
- [ ] **Pure Operations:** All operation methods except `indexSet` are `pure`; operator implementations are checked for purity.
- [ ] **Operator Desugaring:** Rewrite operators to `SumL`/`SumR`-style static calls with left-first resolution; derived operators (`!=`, `<`, `+=`, `++`) with single evaluation of the target.
- [ ] **Typed Primitives:** Declare primitives, `str` and arrays as real types (`primitive i32 : Sum<self>, ...`) in `std.core`, with operations lowered to LLVM intrinsics and boxing to `Object`.
- [ ] **Arithmetic Contracts:** The v0.1 overflow, division and shift checks become preconditions of the `std.core` operations; NaN comparisons are contract violations; `wrappingAdd`/`wrappingSub`/`wrappingMul` and `truncate<T>()`.
- [ ] **Bitwise Blueprints:** `BitAnd`, `BitOr`, `BitXor`, `Shl`, `Shr`, `BitNot`.
- [ ] **Conversions as Blueprints:** Generalize the v0.1 conversion rules into `Cast<T>` / `Widen<T>` (with the round-trip contract), so user classes can declare conversions; several `cast` methods per type, never called by name.
- [ ] **Conditional Implementations:** `when` clauses in headers (e.g. `T[] : Ord<self> when T : Ord<T>`).
- [ ] **Type Tests:** `T implements B` (compile-time, narrowing) and `instanceof` on blueprints and boxed primitives; type tests in contracts.
- [ ] **Scoped Instances:** `implement ... for` blocks (with `self`), instance import/export, and coherence checking.
- [ ] **Operation Bounds:** Generic bounds such as `T : Sum<self>`, satisfied when the operation resolves (including widening of the other operand), with the instance chosen at the call site. Scoped instances only satisfy bounds of generic methods, never type parameters of generic classes or blueprints.

### v1.6.0: Core Library
*Moved forward from v3.0 (the iteration blueprints from v2.0): the primitive types get their full `std.core` API as soon as operations, overload sets and laws exist.*
- [ ] **Object Blueprints:** `Printable`, `Hashable` (with its law) and `Clonable` in `std.core`; `Object.typeName()`. Every primitive and `str` implements `Hashable` and `Printable`.
- [ ] **Zero Values:** `Zero` (a shared `static pure zero()`, computed once per type: every numeric type, `bool`, `char`, `str` with `""`, and classes whose fields are all `final` and `Zero`) and `Fresh` (a constructor without parameters, run for every zero value) in `std.core`; a type implements at most one. They replace the built-in zero values of v0.1 and v0.2: a field without an initializer starts with its type's zero value, so only fields of types without one must be assigned in every constructor, and `new T[n]` needs `T : Zero`, `T : Fresh` or a nullable `T`. A zero value that depends on itself, through `zero()`, a constructor or field initializers, is a compile error.
- [ ] **Printable Everywhere:** `str : Sum<Printable>` (`"Count: " + n` for any `Printable`), and `Logger` / `DefaultLogger` taking `Printable`, replacing the v0.1 primitive-only versions.
- [ ] **Numeric Members:** `MIN_VALUE` / `MAX_VALUE`, `NaN` / `INFINITY`, `isNaN()` / `isFinite()`, and the read-only `numerator` / `denominator` fields of fractions.
- [ ] **`char` Helpers:** `isDigit()`, `isLetter()`, `isWhitespace()`, `toUpperCase()`, `toLowerCase()`.
- [ ] **`str` API:** `byteLength`, `substring`, `indexOf` (overload set), `contains`, `startsWith`, `endsWith`, `split`, `trim`, `isEmpty`, `toUpperCase` / `toLowerCase`, `toChars`, `toBytes`, `fromChars`, all with their contracts.
- [ ] **Iteration:** `Iterable<T>` / `Iterator<T>`; `T[]` and `str` are `Iterable`; `Range<T>` (`a..b`, `a..=b`) as a value for `T : Step & Ord<self>`.
- [ ] **For-Each Loops:** The built-in array loops of v0.1 become ordinary `Iterable<T>` loops, so `for (x : xs)` works over any `Iterable`, including user classes; the counting-loop lowering stays as an optimization for arrays and `str`.
- [ ] **Ranges as Values:** The range syntax of v0.1 loops and v1.4 quantifiers becomes a `Range<T>` expression (`Range<i32> r = -5..5;`), so range loops and quantifiers work over any `Iterable`, including ranges of `char` and user types; the counting-loop lowering stays as an optimization for integer ranges.
- [ ] **Core Library:** Write `stdlib/core` from scratch to the current design (the old library was removed after v0.2.0): `str`, `Eq` and `Ord` replace its `String`, `Equatable` and `Comparable`.

---

## Phase 3: Functional, Collections & Async (v2.x)
*Goal: Modernize the language with functional paradigms, a collections library and concurrency.*

### v2.0.0: Functional Constructs
- [ ] **Lambdas:** Syntax for anonymous functions `(x) => x * x`, with typed and untyped parameters.
- [ ] **Function Types:** First-class function type signatures (e.g., `Function<T, U>`), including operations as values (`i32.sumL`), and `pure Function<...>` for function values called in contracts.
- [ ] **Closures:** Variable capture logic for lambdas.
- [ ] **Pattern Matching:** `match` with type patterns and constant patterns, no fall-through, `default` required unless the subject is `bool`.

### v2.1.0: Collections
*Moved forward from v3.0: needs generics, operations, `Iterable` and lambdas, and is needed by `Future.all` in v2.3.*
- [ ] **Blueprints:** `Collection<T>`, `List<T>`, `Set<T>`, `Map<K, V>` in `std.collections`, with their contracts.
- [ ] **Implementations:** `ArrayList`, plus set and map implementations; `ArrayList.of(T[])`.
- [ ] **Operations:** `+` and `[]` on collections through the operation blueprints.
- [ ] **Higher-Order Methods:** `filter`, `map`, `reduce`, `sortBy`.
- [ ] **Collections Library:** Write `stdlib/collections` from scratch to the current design.

### v2.2.0: Error Handling
- [ ] **Exception System:** `try`, `catch`, `finally` blocks; contract violations become catchable `BluePrintException`s.
- [ ] **Throws Specification:** `throws` clause in blueprints, checked at blueprint implementations; blueprintless methods get an inferred throw set; combined blueprints allow only exceptions all of them list.
- [ ] **Exceptional Postconditions:** `ensures: (throws E) ==> P`, checked only when `E` escapes; other `ensures` only on normal return.
- [ ] **Try-With-Resources:** `AutoCloseable` in `std.core`; `close()` in reverse order, suppressed exceptions.
- [ ] **Destructor Rule:** A destructor whose inferred throw set is not empty is a compile error.
- [ ] **Parsing:** Static `parse(text)` on every numeric primitive (`i32.parse("42")`), throwing `ParseException` (moved from v3.0: the first library API that needs exceptions).

### v2.3.0: Concurrency
- [ ] **Async/Await:** State machine generation for `async` methods; calls start eagerly on a work-stealing thread pool; unawaited failures go to the unhandled-error handler.
- [ ] **Future Type:** `Future<T>` in `std.core`, with `get()`, `isDone()`, `Future.all`, `Future.delay` and `Future.completed`.
- [ ] **Async Contracts:** `requires` at the call; `ensures` against the completed value, failing the future.
- [ ] **Synchronization:** `synchronized` (reentrant object lock, contract checks inside the lock) and `lockfree` methods, checked against synchronized blueprint contracts; `volatile` fields.
- [ ] **Threads:** `Runnable` in `std.core`, `Thread` in `std.concurrent`.
- [ ] **Library Types:** `Channel<T>`, `BufferedChannel<T>`, `UnbufferedChannel<T>` with async `send`/`receive`; `AtomicInteger` and `AtomicReference<T>` classes; `Mutex`/`Condition`.

---

## Phase 4: Ecosystem (v3.x)
*Goal: Complete the standard library and reach production-quality tooling.*

### v3.0.0: Standard Library
- [ ] **I/O:** `FileSystem` / `NativeFileSystem` / `Files` in `std.io`, built on exceptions and `AutoCloseable`.
- [ ] **Text, Math, Time:** Text formatting, `MathFunctions` / `Math`, `DateTime`.
- [ ] **Remaining Libraries:** Write the remaining `stdlib/` bundles (`io`, `math`, `text`, `time`, `network`, `concurrent`) from scratch to the current design.

### v3.1.0: Compilation Polish
- [ ] **Contract Modes:** `--contracts=on|off`. `off` removes all runtime checks, built-in ones included (undefined behaviour on violation); `default` clauses always run.
- [ ] **Static Analysis:** An SMT solver finds counterexamples (proven violations become compile errors) and proves checks redundant (removing them). It never rejects a program that isn't proven wrong.
- [ ] **Diagnostics:** Final format of compile-time and runtime contract violation messages.

---

## Phase 5: Self-Hosting (v4.x)
*Goal: Write the BluePrint compiler in BluePrint itself.*

### v4.0.0: LLVM Library
- [ ] **Foreign Function Interface:** Declare and call C functions from BluePrint (`extern` declarations, C-compatible primitive types, raw pointers kept behind a safe wrapper), and link native libraries. This is the first feature that needs it.
- [ ] **Native Dependencies:** A `native:` section in the manifest names the system libraries a bundle needs (`llvm >= 18`). Such bundles never ship with the compiler: they are installed explicitly, and the compiler checks that the system library is present, reporting a clear error if it isn't.
- [ ] **LLVM Bindings:** An `llvm` bundle (not part of `std`, because LLVM can't be assumed to be installed) wrapping the LLVM C API: contexts, modules, types, functions, basic blocks, the IR builder, verification, optimization passes, and object file emission.
- [ ] **Safe API:** LLVM handles as classes that free their native objects in their destructors; blueprints with contracts for the invariants LLVM assumes (for example, a builder positioned inside a block, operands of matching types).
- [ ] **Validation:** Rebuild a small compiler pipeline in BluePrint (e.g. an expression language that compiles to an executable) to prove the bindings are complete.

### v4.1.0: BluePrint in BluePrint
- [ ] **Self-Hosted Compiler:** Rewrite the lexer, parser, AST, type checker, contract injector and code generator in BluePrint, using the LLVM library for code generation.
- [ ] **Bootstrap:** Compile the new compiler with the C++ compiler (stage 1), then with itself (stage 2), and check that stage 2 reproduces itself (stage 3 identical to stage 2).
- [ ] **Parity:** The self-hosted compiler passes the full test suite with output identical to the C++ compiler, including diagnostics and contract violation messages.
- [ ] **Switch-Over:** The self-hosted compiler becomes the reference implementation; the C++ compiler is kept only as the bootstrap compiler, frozen at the language version needed to build stage 1.
