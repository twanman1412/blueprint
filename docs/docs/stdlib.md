# Standard Library

The BluePrint standard library provides essential functionality through a blueprint-first approach. Standard library components are specified as blueprints, which user classes can implement, and come with built-in implementations that can be used directly.

The library is organized in bundles (see [Modules](modules.md#standard-library-organization)). Like any other bundle, `std.core` is never available implicitly. A file inside a bundle whose manifest lists `std.core` can use its names without an import. A standalone file, with no manifest above it, must import `std.core` (or a bundle that depends on it). Names from every other bundle are imported per file. See [Dependencies are explicit](modules.md#modules).

## Core (std.core)

### Application
The entry point of a BluePrint program:

```blueprint
blueprint Application {
    public static main(args) {
        input: args: str[];
        output: void;
    }
}

class MyApp : Application {
    public static void main(str[] args) {
        DefaultLogger.log("Hello, BluePrint!");
    }
}
```

### Object
The root **class** of every type. Every class implicitly extends `Object`, and primitives are subtypes of it. It provides `==` as **reference equality**, and the name of the object's runtime type:

```blueprint
class Object : Eq<self> {
    public static bool eqL(self l, self r) { ... }   // l and r are the same object
    public pure str typeName() { ... }                // "Money", "i32", ...
}
```

Classes that need value equality implement `Eq<self>` themselves. Identity is always available as `Object.eqL(a, b)`. See [Every type has ==](operators.md#every-type-has-).

Everything else is opt-in through small blueprints. Their methods are `pure`, so contracts can use them. Blueprints never list `Object` as a parent: every type that implements them already is one.

```blueprint
blueprint Printable {
    public pure toString() {
        output: str;
    }
}

blueprint Hashable {
    public pure hashCode() {
        output: i32;
        // Law: equal values have equal hash codes (never checked at runtime)
        ensures: forall other: self ==> (this == other) ==> (hashCode == other.hashCode());
    }
}

blueprint Clonable {
    public pure clone() {
        output: self;
        ensures: clone == this;                  // equal value...
        ensures: !Object.eqL(clone, this);       // ...but a different object
    }
}
```

`Clonable`'s two postconditions can only both hold when the class has **value** equality. For a class that still uses `Object`'s reference equality the contradiction is provable, so the compiler rejects it.

### Zero values

A type's **zero value** is what a field without an initializer starts with, and what fills the slots of `new T[n]`. Two blueprints give a type one, and a type implements at most one of them:

```blueprint
// One value, shared by every use: for types whose values can't change
blueprint Zero {
    public static pure zero() {
        output: self;
    }
}

// A new object for every use: for classes with state that changes
blueprint Fresh {
    public new() { }
}
```

- **`Zero`.** `zero()` runs once per type, on first use, and every zero value of the type is that one value. Every numeric type (`0`), `bool` (`false`), `char` (`'\0'`) and `str` (`""`) implement it. Because the value is shared, a class can only implement `Zero` when all its fields are `final` and their types implement `Zero` too: then nothing can tell one use of the value from another.
- **`Fresh`.** The class needs a constructor without parameters (a class without a constructor has one implicitly). Every zero value is a new object, `new T()`, so no two fields or array slots ever share one.
- **Nullable types.** `T?` has `null` as its zero value, without a blueprint.

| Where | `T : Zero` | `T : Fresh` | Neither |
|-------|------------|-------------|---------|
| A field without an initializer | Starts as `T.zero()` | Starts as `new T()`, as if declared `= new T()` | Must be assigned by the end of every constructor |
| `new T[n]` | Every slot holds `T.zero()` | Every slot holds its own `new T()` | Needs a fill value: `new T[n](value)` |

A zero value must not depend on itself. The compiler follows what each zero value needs: the body of `zero()`, and for `Fresh` the constructor, the field initializers it runs, and the zero values of the fields without one. A cycle is a compile error:

```blueprint
class Node : Fresh {
    private Node next;   // COMPILE ERROR: new Node() needs a new Node for next, which needs another, ...
}

class Link : Fresh {
    private Link? next;  // fine: the zero value of Link? is null
}
```

In generic code, a bound gives a type parameter a zero value: `class Buffer<T : Zero>` can declare `T[] items = new T[16];`, and so can `class Pool<T : Fresh>`, with a new object in every slot.

### Logger
Logging for applications. Every method takes any `Printable` value:

```blueprint
blueprint Logger {
    public static log(message)   { input: message: Printable; output: void; }
    public static debug(message) { input: message: Printable; output: void; }
    public static warn(message)  { input: message: Printable; output: void; }
    public static error(message) { input: message: Printable; output: void; }
}
```

The default implementation is the class `DefaultLogger`:

```blueprint
class LoggingApp : Application {
    public static void main(str[] args) {
        DefaultLogger.log("Application started with " + args.length + " arguments");
        DefaultLogger.log(args.length);          // any Printable value
        DefaultLogger.debug("Debug information");
        DefaultLogger.warn("Warning message");
        DefaultLogger.error("Error occurred");
    }
}
```

### Resources, Tasks and Iteration

These blueprints are used by language constructs, which is why they live in `std.core`:

| Blueprint / class | Used by | See |
|-------------------|---------|-----|
| `AutoCloseable` (`close()`, `pure isClosed()`) | `try`-with-resources | [Memory Management](memory.md#try-with-resources-pattern) |
| `Iterable<T>` (`iterator()`), `Iterator<T>` (`pure hasNext()`, `next()`) | `for (x : xs)`, `forall x in xs` | [Ranges and Iteration](types.md#ranges-and-iteration) |
| `Range<T>` | `a..b`, `a..=b` | [Ranges and Iteration](types.md#ranges-and-iteration) |
| `Runnable` (`run()`) | `Thread` | [Concurrency](concurrency.md#os-threads) |
| `Future<T>` | `async`, `await` | [Concurrency](concurrency.md#async-and-await) |

`Future<T>` provides `get()` (blocks the current thread), `pure isDone()`, and the static helpers `Future.all(List<Future<T>>) -> Future<T[]>`, `Future.delay(u32 millis) -> Future<void>` and `Future.completed(T value) -> Future<T>`.

### Operation Blueprints (std.core.ops)

The blueprints behind every operator and conversion. Every method they require is [`pure`](blueprints.md#pure-methods) except `indexSet`. See [Operations](operators.md) for the full rules.

| Blueprint | Operators | Required static methods |
|-----------|-----------|-------------------------|
| `Sum<T, R = self>` = `SumL` + `SumR` | `+`, `+=` | `sumL(self, T) -> R`, `sumR(T, self) -> R` |
| `Sub<T, R = self>` = `SubL` + `SubR` | `-`, `-=` | `subL`, `subR` |
| `Mul<T, R = self>` = `MulL` + `MulR` | `*`, `*=` | `mulL`, `mulR` |
| `Div<T, R = self>` = `DivL` + `DivR` | `/`, `/=` | `divL`, `divR` |
| `Mod<T, R = self>` = `ModL` + `ModR` | `%`, `%=` | `modL`, `modR` |
| `BitAnd<T, R = self>` = `BitAndL` + `BitAndR` | `&`, `&=` | `bitAndL`, `bitAndR` |
| `BitOr<T, R = self>` = `BitOrL` + `BitOrR` | `\|`, `\|=` | `bitOrL`, `bitOrR` |
| `BitXor<T, R = self>` = `BitXorL` + `BitXorR` | `^`, `^=` | `bitXorL`, `bitXorR` |
| `Shl<T, R = self>` = `ShlL` + `ShlR` | `<<`, `<<=` | `shlL`, `shlR` |
| `Shr<T, R = self>` = `ShrL` + `ShrR` | `>>`, `>>=` | `shrL`, `shrR` |
| `Neg<R = self>` | unary `-` | `neg(self) -> R` |
| `Not<R = self>` | `!` | `not(self) -> R` |
| `BitNot<R = self>` | `~` | `bitNot(self) -> R` |
| `Step` | `++`, `--` | `succ(self) -> self`, `pred(self) -> self` |
| `Eq<T>` = `EqL` + `EqR` | `==`, `!=` | `eqL(self, T) -> bool`, `eqR(T, self) -> bool` |
| `Ord<T>` = `OrdL` + `OrdR` | `<`, `<=`, `>`, `>=` | `cmpL(self, T) -> i32`, `cmpR(T, self) -> i32` |
| `Index<K, V>` | `c[k]` | `index(self, K) -> V` |
| `IndexSet<K, V>` | `c[k] = v` | `indexSet(self, K, V) -> void` |
| `Cast<T>` | `(T) x` | `cast(self) -> T` |
| `Widen<T>` : `Cast<T>` | implicit conversion | `cast(self) -> T`, lossless (round-trip contract) |

The primitive types declare these blueprints in their own headers (see [Built-in Types](operators.md#built-in-types)):

- Every numeric type has arithmetic, `Step` and `Ord`. Signed integers, floats and fractions have `Neg`; unsigned integers don't.
- Every integer type has the bitwise blueprints. All integer types can be compared with each other.
- Numeric types have lossless widenings and explicit casts between them.
- `bool` has `Not`, `Eq<self>` and the non-short-circuit `BitAnd`, `BitOr`, `BitXor`.
- `char` has `Ord<self>`, `Step` and widenings to `u32`, `i64` and `u64`.
- Every numeric type, `bool`, `char` and `str` implement [`Zero`](#zero-values): `0`, `false`, `'\0'` and `""`.
- Every array type `T[]` has `Sum<self>` (concatenation), `Index<u32, T>`, `IndexSet<u32, T>`, `Eq<self>`, `Ord<self> when T : Ord<T>`, and is `Iterable<T>`.

### Numeric Types

Every numeric primitive provides constants and helper methods:

| Member | Types | Meaning |
|--------|-------|---------|
| `MIN_VALUE`, `MAX_VALUE` | integers, floats | Smallest and largest value (`i32.MAX_VALUE`) |
| `NaN`, `INFINITY` | floats | Special values (`f64.NaN`) |
| `isNaN()`, `isFinite()` | floats | Tests; comparing a NaN is a contract violation |
| `wrappingAdd`, `wrappingSub`, `wrappingMul` | integers | Arithmetic that wraps on overflow instead of violating a contract |
| `truncate<T>()` | integers | Keep the low bits of a value as a narrower integer type |
| `parse(text)` | all | Static: `i32.parse("42")`, `f64.parse("2.5")`; throws `ParseException` on malformed input |
| `numerator`, `denominator` | fractions | Read-only fields; the fraction is always in lowest terms |

`char` provides `isDigit()`, `isLetter()`, `isWhitespace()`, `toUpperCase()` and `toLowerCase()`.

### str

`str` is the only string type: an immutable Unicode string with value equality, lexicographic order, concatenation and read-only indexing. It is stored as UTF-8; `length` and indexing count characters. See [Strings](types.md#strings).

```blueprint
// std.core (conceptual): str's operations and methods
primitive str : Sum<self>, Sum<Printable>, Ord<self>, Index<u32, char>, Iterable<char>,
                Hashable, Printable, Zero {
    // length and byteLength are read-only fields: s.length, s.byteLength

    public pure substring(start, end) {
        input: start: u32, end: u32;
        output: str;
        requires: start <= end && end <= this.length;
        ensures: substring.length == end - start;
    }

    public pure indexOf {
        overload (part: str) {
            output: i32;
            ensures: (indexOf == -1) <==> !this.contains(part);
        }
        overload (part: str, from: u32) {
            output: i32;
            requires: from <= this.length;
            ensures: indexOf == -1 || (indexOf >= from && indexOf < this.length);
        }
    }

    public pure contains(part)   { input: part: str;   output: bool; }
    public pure startsWith(part) { input: part: str;   output: bool; }
    public pure endsWith(part)   { input: part: str;   output: bool; }
    public pure split(separator) { input: separator: str; output: str[]; requires: separator.length > 0; }
    public pure trim()           { output: str; ensures: trim.length <= this.length; }
    public pure isEmpty()        { output: bool; ensures: isEmpty <==> this.length == 0; }

    public pure toUpperCase()    { output: str; }   // may change the length ("ß" -> "SS")
    public pure toLowerCase()    { output: str; }

    public pure toChars()        { output: char[]; ensures: toChars.length == this.length; }
    public pure toBytes()        { output: u8[]; ensures: toBytes.length == this.byteLength; }
    public static pure fromChars(chars) { input: chars: char[]; output: str; ensures: fromChars.length == chars.length; }
}
```

A note on `length`: on `str` and arrays it is a read-only **field** (`s.length`), because it is part of the value. On collections it is a **method** (`list.length()`), because a blueprint can't declare fields.

## Collections Framework (std.collections)

Generic collection classes with bounds, such as `HashMap<K : Hashable, V>` or `TreeMap<K : Ord<self>, V>`, need **intrinsic** instances for their key type: a scoped `implement Hashable for Point` is not enough (see [Where instances are chosen](operators.md#where-instances-are-chosen)).

### Collection<T>
Base collection blueprint:

```blueprint
blueprint Collection<T> : Iterable<T> {
    public pure length() {
        output: u32;
    }

    public pure contains(item) {
        input: item: T;
        output: bool;
    }

    public pure isEmpty() {
        output: bool;
        ensures: isEmpty <==> this.length() == 0;
    }
}
```

### List<T>
An ordered, resizable sequence. Lists concatenate with `+` and support indexing:

```blueprint
blueprint List<T> : Collection<T>, Sum<self>, Index<u32, T>, IndexSet<u32, T> {
    public pure get(index) {
        input: index: i32;
        output: T;
        requires: index >= -1 && index < this.length();
        requires: index >= 0 || this.length() > 0;
        default: index == -1 ==> this.get((i32) this.length() - 1);   // -1 means the last element
        ensures: index >= 0 ==> get == this[(u32) index];
    }

    public add(item) {
        input: item: T;
        output: void;
        ensures: this.contains(item);
        ensures: this.length() == old(this.length()) + 1;
    }

    public pure toArray() {
        output: T[];
        ensures: toArray.length == this.length();
    }

    public filter(predicate) {
        input: predicate: pure Function<T, bool>;
        output: List<T>;
        ensures: filter.length() <= this.length();
        ensures: forall item in filter ==> predicate(item);
    }

    public map<U>(transform) {
        input: transform: Function<T, U>;
        output: List<U>;
        ensures: map.length() == this.length();
    }

    public reduce<A>(initial, combine) {
        input:
            initial: A,
            combine: Function<A, T, A>;
        output: A;
        default: this.length() == 0 ==> initial;
    }

    public sortBy(comparator) {
        input: comparator: pure Function<T, T, i32>;
        output: void;
        ensures: forall i in 1..this.length() ==> comparator(this[i - 1], this[i]) <= 0;
    }
}

List<i32> a = ArrayList.of({1, 2});     // of takes an array: there are no varargs
List<i32> b = ArrayList.of({3});
List<i32> both = a + b;                  // [1, 2, 3]: a new list
```

The implementation is `ArrayList<T>`, with a constructor `new ArrayList<T>()` and the static factory `ArrayList.of(T[] items)`.

### Set<T>
Unique element collection:

```blueprint
blueprint Set<T> : Collection<T> {
    public add(item) {
        input: item: T;
        output: bool;
        ensures: this.contains(item);
        ensures: add ==> (this.length() == old(this.length()) + 1);
        ensures: !add ==> (this.length() == old(this.length()));
    }

    public remove(item) {
        input: item: T;
        output: bool;
        ensures: !this.contains(item);
        ensures: remove ==> (this.length() == old(this.length()) - 1);
    }
}
```

Sets and maps compare elements and keys with `==`, so a class used as an element or key should implement `Eq<self>` (and `Hashable` for hash-based implementations such as `HashSet` and `HashMap`). Without that, `Object`'s reference equality applies.

### Map<K, V>
Key-value mapping. `map[key]` returns `null` for a missing key:

```blueprint
blueprint Map<K, V> : Index<K, V?>, IndexSet<K, V> {
    public put(key, value) {
        input: key: K, value: V;
        output: V?;                                  // the previous value, if any
        ensures: this.get(key) == value;
    }

    public pure get(key) {
        input: key: K;
        output: V?;
        ensures: (get == null) <==> !this.containsKey(key);
    }

    public pure containsKey(key) {
        input: key: K;
        output: bool;
    }

    public pure length() {
        output: u32;
    }
}
```

## I/O System (std.io)

### FileSystem
File operations, as a blueprint so that tests can substitute their own implementation:

```blueprint
blueprint FileSystem {
    public readFile(filename) {
        input: filename: str;
        output: str;
        throws: IOException, FileNotFoundException;
        ensures: (throws FileNotFoundException) ==> !this.fileExists(filename);
    }

    public writeFile(filename, content) {
        input: filename: str, content: str;
        output: void;
        throws: IOException;
        ensures: this.fileExists(filename);
    }

    public pure fileExists(filename) {
        input: filename: str;
        output: bool;
    }
}
```

`NativeFileSystem` implements it for the real file system. For quick scripts, the class `Files` offers the same operations as static methods: `Files.readAllText(path)`, `Files.writeAllText(path, content)` and `Files.exists(path)`.

## Concurrency (std.concurrent)

| Type | Purpose |
|------|---------|
| `Thread` | Runs a `Runnable` on its own OS thread: `start()`, `join()`, static `sleep(millis)` |
| `Channel<T>`, `BufferedChannel<T>`, `UnbufferedChannel<T>` | Message passing between tasks with async `send`/`receive` |
| `AtomicInteger`, `AtomicReference<T>` | Lock-free atomic values (`get`, `set`, `compareAndSwap`, `getAndSet`) |
| `Mutex`, `Condition` | Low-level locking for OS-thread code; `synchronized` is usually simpler |

See [Concurrency](concurrency.md).

## Mathematical Operations (std.math)

### Math
Mathematical utilities, specified by the blueprint `MathFunctions` and implemented by the class `Math`. Static methods are always called through a class, never through a blueprint name. Generic functions use [operation bounds](types.md#operation-bounds), so they work for every type with the required operators:

```blueprint
blueprint MathFunctions {
    public static pure sqrt(x) {
        input: x: f64;
        output: f64;
        requires: x >= 0.0;
        ensures: sqrt * sqrt >= x - 0.001 && sqrt * sqrt <= x + 0.001;
    }

    public static pure abs<T : Ord<self> & Neg>(x) {
        input: x: T;
        output: T;
        ensures: abs >= x;
        ensures: abs == x || abs == -x;
    }

    public static pure max<T : Ord<self>>(a, b) {
        input: a: T, b: T;
        output: T;
        ensures: max >= a && max >= b;
        ensures: max == a || max == b;
    }
}

class Math : MathFunctions { ... }

i32  m1 = Math.max(3, 7);              // 7
fr64 m2 = Math.max(1/3, 1/4);          // 1/3: constants without other context are fr64
str  m3 = Math.max("apple", "pear");   // "pear"
```

## Usage Example

```blueprint
import [Map, HashMap] from bundle std.collections;
import [FileSystem, NativeFileSystem] from bundle std.io;

class WordCounter : Application {
    public static void main(str[] args) {
        FileSystem files = new NativeFileSystem();

        try {
            str content = files.readFile(args[0]);
            Map<str, i32> counts = new HashMap<str, i32>();

            for (str word : content.split(" ")) {
                counts[word] = (counts[word] ?? 0) + 1;
            }

            DefaultLogger.log("Distinct words: " + counts.length());
        } catch (IOException e) {
            DefaultLogger.error("Error processing file: " + e.getMessage());
        }
    }
}
```

This blueprint-first approach ensures that all standard library functionality has well-defined contracts and can be safely extended or replaced by user implementations.
