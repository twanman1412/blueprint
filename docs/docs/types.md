# Type System

BluePrint has a strong static type system with generics, blueprint-based multiple inheritance, and non-null references by default. Every type is a real type, primitives included.

## Primitive Types

Primitive types are real types, declared in `std.core` like classes. Their operators come from the [operation blueprints](operators.md) in their declarations (`primitive i32 : Sum<self>, Ord<self>, ...`), so a primitive can be used anywhere a class can: as a type argument checked against bounds, in `implements` and `instanceof` tests, or as an `Object` (boxed, with its type kept). See [Built-in Types](operators.md#built-in-types).

### Integer Types

| Type | Size | Range | Description |
|------|------|-------|-------------|
| `i8` | 8-bit | -128 to 127 | Signed byte |
| `i16` | 16-bit | -32,768 to 32,767 | Signed short |
| `i32` | 32-bit | -2³¹ to 2³¹-1 | Signed integer |
| `i64` | 64-bit | -2⁶³ to 2⁶³-1 | Signed long |
| `u8` | 8-bit | 0 to 255 | Unsigned byte |
| `u16` | 16-bit | 0 to 65,535 | Unsigned short |
| `u32` | 32-bit | 0 to 2³²-1 | Unsigned integer |
| `u64` | 64-bit | 0 to 2⁶⁴-1 | Unsigned long |

### Floating Point Types

| Type | Size | Description |
|------|------|-------------|
| `f32` | 32-bit | Single precision floating point |
| `f64` | 64-bit | Double precision floating point |

### Other Primitives

| Type | Description |
|------|-------------|
| `bool` | Boolean (true/false) |
| `char` | A Unicode scalar value (32 bits) |
| `str` | Immutable Unicode string, stored as UTF-8 (see [Strings](#strings)) |
| `void` | No value (for methods that don't return) |

### Fraction Types

Fractions are exact rational numbers of **fixed** size. An operation whose reduced result doesn't fit the components is a contract violation, like integer overflow.

| Type | Description |
|------|-------------|
| `fr32` | Fractional value with two i16 components (numerator/denominator) |
| `fr64` | Fractional value with two i32 components (numerator/denominator) |

The components are available as read-only fields, `frac.numerator` and `frac.denominator`.

#### Automatic Canonical Reduction

Every `fr32` and `fr64` value is automatically reduced to its canonical (lowest-terms) form after **every arithmetic step** using the Euclidean GCD algorithm. Sign normalisation is also applied so that the denominator is always positive. Negative fractions carry their sign in the numerator only.

```
1/2 + 1/4  →  6/8  →  reduced to  3/4  ✓
3/4 * 2/3  →  6/12 →  reduced to  1/2  ✓
-1/2       →  stored as  -1/2  (numerator negative, denominator positive)
1/(-2)     →  normalised to  -1/2  automatically
```

```blueprint
// Fractional arithmetic maintains exact precision.
// 1/2 is a constant expression: evaluated exactly, then stored as an fr64
fr64 half = 1/2;
fr64 third = 1/3;
fr64 result = half + third;  // Exactly 5/6, not 0.833333...

// Fractional operations with integers (exact arithmetic)
fr64 withInt = result + 1;   // Exactly 11/6
fr64 doubled = result * 2;   // Exactly 5/3
i32 wholeNumber = 5;
fr64 mixed = half + wholeNumber; // Exactly 11/2

// Reduction across a chain: each step is reduced before it feeds the next
fr64 complex = (1/3) * 6 + (2/5); // step 1: 6/3 → 2/1; step 2: 2/1 + 2/5 → 12/5

// Sign normalisation — denominator always positive
fr64 neg = -3/4;    // stored as -3/4
fr64 neg2 = 3/(-4); // normalised to -3/4 automatically

// Type promotion rules:
// fr32/fr64 + integer = fr32/fr64 (exact: the integer widens to the fraction type)
// fr32 + fr64 = fr64 (exact: fr32 widens to fr64)
// fr32/fr64 + float = float (declared explicitly, rounds to floating point)
f64 floatValue = 3.14;
f64 converted = result + floatValue;  // Becomes floating point: ~3.9733333...

// Examples of type promotion
fr32 smallHalf = 1/2;
i32 five = 5;
fr32 exactSum = smallHalf + (i16) five;      // Exactly 11/2 (fr32); i32 only widens to fr64
f32 floatNum = 2.5;
f32 floatResult = smallHalf + floatNum;      // 3.0 (float)

// Overflow is a contract violation: the reduced result must fit the components
fr64 big = 1/2147483647;
fr64 tooBig = big * big;   // BluePrintException: the denominator doesn't fit an i32

// Explicit conversion when needed (fr64 : Cast<f64>, Cast<i32>)
f64 approximate = (f64) result;     // 0.8333333333333334 (nearest f64)
i32 truncated = (i32) result;       // 0 (truncates towards zero)

// Practical example: Recipe scaling with exact fractions
fr64 recipeServings = 4/1;           // Stored as 4/1
fr64 desiredServings = 6/1;          // Stored as 6/1
fr64 scaleFactor = desiredServings / recipeServings;  // 6/4 → reduced to 3/2

fr64 originalFlour = 2/1;            // 2 cups flour
fr64 scaledFlour = originalFlour * scaleFactor;      // 2/1 * 3/2 → 6/2 → reduced to 3/1

fr64 originalSugar = 3/4;            // 3/4 cup sugar
fr64 scaledSugar = originalSugar * scaleFactor;      // 3/4 * 3/2 → 9/8 (already reduced)

DefaultLogger.log("Scale factor: " + scaleFactor.toString());     // "3/2"
DefaultLogger.log("Scaled flour: " + scaledFlour.toString());     // "3/1"
DefaultLogger.log("Scaled sugar: " + scaledSugar.toString());     // "9/8"
```

Integer division of **variables** stays integer division: with `i32 a = 1, b = 2`, `a / b` is `0`. Only constant expressions such as `1/2` are evaluated as exact fractions (see [Numeric literals](operators.md#numeric-literals)). To divide variables exactly, widen one operand first: `(fr64) a / b` is `1/2`.

> **Promotion is not a special rule**: The promotion rules above come from the general [conversion rules](operators.md#conversions-castt-and-wident). An operand only converts implicitly if it widens **losslessly** (`i32 : Widen<fr64>`), and lossy combinations are declared as operations (`fr64 : Sum<f64, f64>`). Any other combination is a compile error that asks for an explicit cast. See [Built-in Types](operators.md#built-in-types).

## Strings

`str` is BluePrint's only string type: an immutable sequence of Unicode characters (`char`, one per Unicode scalar value). It is a primitive type ([declared](operators.md#arrays-and-strings) with its operations), so it has value equality, ordering and concatenation, and its methods are part of the type:

```blueprint
str name = "World";
str greeting = "Hello, " + name;            // Concatenation: Sum<self>
str report = "Items: " + 3;                 // Any Printable value: Sum<Printable>

char first = greeting[0];                   // Read-only indexing: Index<u32, char>
u32 size = greeting.length;                 // Length in characters, not bytes

bool same = name == "World";                // Value equality
bool before = "apple" < "banana";           // Lexicographic order

str upper = greeting.toUpperCase();         // "HELLO, WORLD"
bool hasWorld = greeting.contains("World"); // true
str[] words = greeting.split(", ");         // {"Hello", "World"}
str part = greeting.substring(0, 5);        // "Hello"

// greeting[0] = 'h';                       // COMPILE ERROR: str has no IndexSet (immutable)
```

To build or edit text character by character, convert to a `char[]` and back: `char[] chars = greeting.toChars();` and `str.fromChars(chars)`. The full method list is in the [Standard Library](stdlib.md#str).

**Representation.** A `str` is stored as UTF-8 together with a flag that records whether it is pure ASCII. `length` and `s[i]` count characters (code points), not bytes. For ASCII strings both are O(1); for other strings indexing has to scan, so prefer `for (char c : s)` over index loops. `s.byteLength` and `s.toBytes()` give the UTF-8 form.

### Strings in Blueprints

```blueprint
blueprint StringUtils {
    public concatenate(a, b) {
        input:
            a: str,
            b: str;
        output: str;
        ensures: concatenate.length == a.length + b.length;
    }

    public trim(text) {
        input: text: str;
        output: str;
        ensures: trim.length <= text.length;
    }
}
```

## Reference Types

### Arrays

All arrays in BluePrint are fixed-size upon declaration. The type definition specifies it's an array but not the size - the size is determined at instantiation:

```blueprint
// Fixed-size array declarations - size determined at instantiation
i32[] numbers = {1, 2, 3, 4, 5};        // Array of 5 integers (fixed)
str[] names = {"Alice", "Bob", "Charlie"}; // Array of 3 strings (fixed)
f64[] measurements = new f64[10];        // 10 floats, all 0.0 (fixed)

// Array access and manipulation
numbers[0] = 42;                         // Set first element
i32 first = numbers[0];                  // Get first element
u32 size = numbers.length;               // Get array size (always 5 for this array)

// Multi-dimensional fixed arrays
i32[][] matrix = new i32[3][4];          // 3x4 matrix (fixed dimensions)
matrix[0][0] = 1;                        // Set element

// Arrays cannot change size after creation
// numbers[5] = 6; // COMPILE ERROR: violates the precondition of indexSet (index < length)
// Use dynamic collections for resizable data

// Concatenation creates a new fixed-size array (arrays implement Sum<self>)
i32[] more = numbers + {6, 7};           // {42, 2, 3, 4, 5, 6, 7}

// Element types and their zero values
str[] blanks = new str[4];               // {"", "", "", ""}: str implements Zero
str?[] slots = new str?[4];              // {null, null, null, null}
Counter[] counters = new Counter[4];     // four different Counters: Counter implements Fresh
Wallet[] wallets = new Wallet[4](w);     // Wallet has no zero value: w in every slot
// Wallet[] bad = new Wallet[4];         // COMPILE ERROR: Wallet has no zero value
```

`new T[n]` creates `n` elements with `T`'s **zero value** (see [Zero values](stdlib.md#zero-values)): `T.zero()` in every slot when `T` implements `Zero`, as the numeric types, `bool`, `char` and `str` do; a new `T()` in each slot when `T` implements `Fresh`; and `null` for a nullable type. For every other type, give a fill value, `new T[n](value)`, which stores the same value (the same reference, for objects) in every slot, or use a `T?[]`.

Arrays are **invariant**, like generic types: a `Dog[]` is not an `Animal[]`, because writing an `Animal` into it would break it.

An array is an object: it lives on the heap and is [reference-counted](memory.md#reference-counting), so assigning or passing one shares it, and it is freed when the last reference goes. Arrays can be fields, parameters, results and elements of other arrays (`i32[][]`), their elements can be objects or nullable (`Coin?[]`), and an array can itself be nullable (`i32[]?`). `T[]` is a final class that extends `Object`, so `numbers.typeName()` gives `i32[]`. Its `length` is a `u32` field that can't be assigned. An index outside `0` to `length - 1` aborts the program, as does a size that doesn't fit a `u32`.

So far, `new T[n][m]` and `+` on arrays don't exist yet: make an array of arrays and fill it with `new T[m]` one by one. Until `Zero` and `Fresh` arrive (v1.6), no class has a zero value, so `new Counter[n]` needs a fill value or a `Counter?[]`. An array literal needs the array type to come from where it goes: a variable, field, parameter or result of an array type. It can't give a type parameter its type (`f({1, 2})` for `f<T>(T[] xs)`), since `{1, 2}` alone has none.

> **Note**: Error messages shown in this documentation are not finalized, as the language implementation is not complete yet.

### Dynamic Collections

For dynamic sizing, use collection classes:

```blueprint
// Dynamic collections from standard library
List<i32> dynamicNumbers = new ArrayList<i32>();
dynamicNumbers.add(42);
dynamicNumbers.add(24);
u32 count = dynamicNumbers.length();     // Dynamic size

Set<str> uniqueNames = new HashSet<str>();
Map<str, i32> nameToAge = new HashMap<str, i32>();

// Collection operations in blueprints
blueprint DynamicProcessor<T> {
    public processItems(items) {
        input: items: List<T>;
        output: List<T>;
        ensures: processItems.length() <= items.length();
    }
}
```

### Array Operations in Blueprints

```blueprint
blueprint ArrayUtils<T> {
    public pure get(array, index) {
        input:
            array: T[],
            index: u32;
        output: T;
        requires: index < array.length;
    }
    
    public set(array, index, value) {
        input:
            array: T[],
            index: u32,
            value: T;
        output: void;
        requires: index < array.length;
        ensures: array[index] == value;
    }
}

```

## Generic Types

### Generic Classes

```blueprint
blueprint Stack<T> {
    public push(item) {
        input: item: T;
        output: void;
        ensures: this.size() == old(this.size()) + 1;
        ensures: this.top() == item;
    }
    
    public pop() {
        output: T;
        requires: this.size() > 0;
        ensures: this.size() == old(this.size()) - 1;
    }
    
    public pure top() {
        output: T;
        requires: this.size() > 0;
    }
    
    public pure size() {
        output: u32;
    }
}

class ArrayStack<T> : Stack<T> {
    private T?[] items;      // T may have no zero value, so the slots are nullable
    private u32 count;
    
    public ArrayStack() {
        this.items = new T?[10];
        this.count = 0;
    }
    
    public void push(T item) {
        if (this.count >= this.items.length) {
            this.resize();
        }
        this.items[this.count++] = item;
    }
    
    public T pop() {
        T item = (T) this.items[--this.count];   // never null below count
        this.items[this.count] = null;           // release the reference
        return item;
    }
    
    public T top() {
        return (T) this.items[this.count - 1];
    }
    
    public u32 size() {
        return this.count;
    }
    
    private void resize() {
        T?[] newItems = new T?[this.items.length * 2];
        for (u32 i = 0; i < this.count; i++) {
            newItems[i] = this.items[i];
        }
        this.items = newItems;
    }
}
```

### Generic Methods

```blueprint
blueprint Utilities {
    public swap<T>(array, i, j) {
        input:
            array: T[],
            i: u32,
            j: u32;
        output: void;
        requires: i < array.length && j < array.length;
        ensures: array[i] == old(array[j]) && array[j] == old(array[i]);
    }
    
    public max<T>(a, b, comparator) {
        input:
            a: T,
            b: T,
            comparator: pure Function<T, T, i32>;
        output: T;
        ensures: comparator(max, a) >= 0 && comparator(max, b) >= 0;
    }
}
```

A class declares a generic method with its type parameters after the name, `public static T larger<T>(T a, T b)`, and a call infers them from the types of its arguments:

```blueprint
i64 big = 10;
i32 small = 20;
Choose.larger(3, 9);          // T = i32
Choose.larger(big, small);    // T = i64: the i32 widens to it
Choose.larger(1, 2.5);        // T = f64: the type both constants reach
Choose.unwrap(new Box<i32>(5));   // T = i32, from a parameter of type Box<T>
```

Each parameter type that mentions a type parameter (`T`, `T?`, `Box<T>`) takes it from its argument's type. When two arguments give it different types, it is the one the other reaches: the wider number, or the superclass. A constant argument only gives a type parameter that no other argument gives, so `larger(small, 1)` is `larger<i32>`. A type parameter that no argument gives, as in `T make<T>()`, is a compile error, for now: calls with explicit type arguments (`parse<i32>(s)`) aren't supported yet.

### Bounded Generics

Generics can be constrained to implement specific blueprints. Several bounds on one parameter are joined with `&`; a comma always starts the next type parameter. A type argument must satisfy all of its bounds. Generics are invariant in BluePrint:

```blueprint
blueprint Serializable {
    public pure serialize() {
        output: str;
    }
}

// Multiple bounds: T must be ordered (Ord, which includes ==) and serializable
blueprint SortedContainer<T : Ord<self> & Serializable> {
    public pure length() { output: u32; }
    public pure contains(item) { input: item: T; output: bool; }
    public pure get(index) {
        input: index: u32;
        output: T;
        requires: index < length();
    }

    public add(item) {
        input: item: T;
        output: void;
        ensures: this.contains(item);
        ensures: forall i in 1..this.length() ==> this.get(i - 1) <= this.get(i);
    }
}

class Name : Ord<self>, Serializable { ... }

class SortedNames : SortedContainer<Name> {
    public void add(Name item) {
        // Can use <, <=, == on items because Name : Ord<self>
    }
    // ... length, contains, get
}

class InvalidList : SortedContainer<Object> {
    // COMPILE ERROR: Object does not implement Ord<self> or Serializable
}
```

The type parameters of generic classes and blueprints can only be satisfied by **intrinsic** instances, declared in the type's own header. A [scoped instance](operators.md#scoped-instances-implement--for) imported in one file can satisfy the bound of a generic *method* call, but never a class's type parameter (see [Where instances are chosen](operators.md#where-instances-are-chosen)).

> **Note**: Error messages shown in this documentation are not finalized, as the language implementation is not complete yet.

```blueprint
// Generics are invariant
class Example {
    public void demonstrateInvariance() {
        List<str> strings = new ArrayList<str>();
        List<Object> objects = new ArrayList<Object>();

        // objects = strings; // COMPILE ERROR
        // strings = objects; // COMPILE ERROR
    }
}
```

### Operation Bounds

Bounds can also require [operation blueprints](operators.md), so generic code can use operators on its type parameters. Inside a bound, `self` refers to the type parameter being constrained:

```blueprint
blueprint Statistics {
    public static pure mean<T : Sum<self> & DivL<i32>>(values) {
        input: values: T[];
        output: T;
        requires: values.length > 0;
    }
}

class Stats : Statistics {
    public static T mean<T : Sum<self> & DivL<i32>>(T[] values) {
        T acc = values[0];
        for (u32 i = 1; i < values.length; i++) {
            acc = acc + values[i];               // T : Sum<self>
        }
        return acc / (i32) values.length;        // T : DivL<i32>
    }
}

f64  m1 = Stats.mean({1.0, 2.0, 4.0});    // f64 / i32: the i32 widens to f64
fr64 m2 = Stats.mean({1/2, 1/3});         // exact: 5/12
Vec2 m3 = Stats.mean(points);             // any class that implements Sum<self> and DivL<i32>
```

A bound such as `T : DivL<i32>` is satisfied when `t / n` with `n: i32` resolves for `T` under the normal [resolution rules](operators.md#resolution-rules), including the lossless widening of `n`. So `f64` satisfies it through `f64 : Div<self>` and `i32 : Widen<f64>`, and `fr64` through `i32 : Widen<fr64>`.

The instance used for each bound is chosen at the call site. See [Where instances are chosen](operators.md#where-instances-are-chosen).

### How Generics Are Compiled

Generic code is **monomorphized**: each combination of type arguments gets its own compiled copy, so `T implements ...` tests and operator calls are resolved per copy, without runtime cost. Type arguments may be nullable types (`List<str?>`) and arrays (`Box<i32[]>`). `T?` with `T = str?` is simply `str?`.

Rules in detail:

- **Each instance is a class.** `Box<i32>` and `Box<str>` are two unrelated classes, with their own static fields; `typeName()` gives `Box<i32>`, and `x instanceof Box<i32>` tests for that instance. A class can extend an instance (`class IntBox : Box<i32>`), and a generic class another generic class (`class LabeledBox<T> : Box<T>`), but not its own type parameter.
- **Checked per instance.** The methods of a generic class are checked for each set of type arguments it is used with, so `(T) value` compiles in a `Narrowing<i8>` but not in a `Narrowing<Dog>`; a generic method is checked for each set its calls infer. Until bounds exist (v1.0), a generic class or method that is never used is only checked for its syntax.
- **No objects of `T`.** `new T()` is a compile error: `T` may stand for a type without that constructor, or for a primitive type. Arrays of `T` are fine: `new T?[n]` holds `n` nulls for every `T`, and the fill form `new T[n](value)` works for every `T`. `new T[n]` without a fill value compiles only in the instances whose `T` has a [zero value](#arrays).
- **Arrays infer too.** A parameter `T[]` takes `T` from the argument's array type, so `last(names)` for `last<T>(T[] xs)` calls `last<str>`.
- **Syntax.** `>>` closes two type argument lists, as in `Box<Box<i32>>`. A generic class whose instances keep growing, such as `class A<T> { A<A<T>>? next; }`, is a compile error once its type arguments nest more than 16 deep.

So far, a generic method is not virtual: it can't be overridden, and it can't have overloads with as many parameters, in its class or its superclasses. The static members of an instance are only used from inside its class (not as `Box<i32>.count`), and a cast to an instance is written with `as` (not `(Box<i32>) x`).

## Multiple Inheritance

A class extends **at most one class** and implements **any number of blueprints**. Every class implicitly extends `Object`. Multiple inheritance therefore always goes through blueprints, which carry contracts but no state.

### Implementing Several Blueprints

```blueprint
blueprint Drawable {
    public draw() {
        output: void;
    }
}

blueprint Movable {
    public move(x, y) {
        input:
            x: f64,
            y: f64;
        output: void;
    }
    
    public getPosition() {
        output: Point;
    }
}

blueprint Resizable {
    public resize(factor) {
        input: factor: f64;
        output: void;
        requires: factor > 0.0;
        ensures: this.getArea() == old(this.getArea()) * factor * factor;
    }
    
    public pure getArea() {
        output: f64;
        ensures: getArea >= 0.0;
    }
}

// Multiple inheritance
class Shape : Drawable, Movable, Resizable {
    protected Point position;
    protected f64 width, height;
    
    public void draw() {
        // Implementation
    }
    
    public void move(f64 x, f64 y) {
        this.position = new Point(x, y);
    }
    
    public Point getPosition() {
        return this.position;
    }
    
    public void resize(f64 factor) {
        this.width *= factor;
        this.height *= factor;
    }
    
    public f64 getArea() {
        return this.width * this.height;
    }
}
```

### Shared Ancestors

Blueprints carry contracts but no state, so a blueprint inherited along two paths causes no ambiguity: there is only one `method()`, and the class must satisfy every contract that reaches it, along every path. There is no casting to "choose a path", since an object's checks are the same whichever reference type it is called through.

```blueprint
blueprint A {
    public method() {
        output: str;
        ensures: method.length > 0;
    }
}

blueprint B : A {
    public method() {
        output: str;
        ensures: method.length > 5;     // in addition to A's clause
    }
}

blueprint C : A {
    public method() {
        output: str;
        ensures: method.length < 10;    // in addition to A's clause
    }
}

class D : B, C {
    public str method() {
        return "123456";                // satisfies length > 0, > 5 and < 10
    }
}

A viaA = new D();
str r = viaA.method();                  // the same checks run as for a D reference
```

The rules for combining contracts are in [Combining Contracts from Several Blueprints](blueprints.md#combining-contracts-from-several-blueprints).

#### Contradictory Contracts

When the combined contracts can be proven contradictory, the class is a compile error:

```blueprint
blueprint BaseCalculator {
    public calculate(value) {
        input: value: f64;
        output: f64;
        ensures: calculate >= 0.0;  // Must be non-negative
    }
}

blueprint PositiveCalculator : BaseCalculator {
    public calculate(value) {
        input: value: f64;
        output: f64;
        ensures: calculate > 0.0;   // Must be positive (compatible with base)
        ensures: calculate >= 0.0;  // Inherited from BaseCalculator
    }
}

blueprint NegativeCalculator : BaseCalculator {
    public calculate(value) {
        input: value: f64;
        output: f64;
        ensures: calculate < 0.0;   // Must be negative (CONFLICTS with PositiveCalculator)
        ensures: calculate >= 0.0;  // Inherited from BaseCalculator
    }
}

// This will cause a compile-time error due to conflicting ensures clauses
class ConflictingCalculator : PositiveCalculator, NegativeCalculator {
    // COMPILE ERROR: Conflicting contracts
    // - PositiveCalculator.calculate ensures: calculate > 0.0
    // - NegativeCalculator.calculate ensures: calculate < 0.0
    // These cannot both be satisfied simultaneously
    
    public f64 calculate(f64 value) {
        // No implementation can satisfy both contracts
        return value;
    }
}
```

**Error Message:**
```
Error: Conflicting blueprint contracts in ConflictingCalculator.calculate()
  Conflict 1: PositiveCalculator ensures: calculate > 0.0
  Conflict 2: NegativeCalculator ensures: calculate < 0.0
  Location: ConflictingCalculator.calculate()
  Resolution: These contracts cannot be satisfied simultaneously.
  Suggestion: Use composition instead of multiple inheritance for conflicting behaviors.
```

> **Note**: Error messages shown in this documentation are not finalized, as the language implementation is not complete yet.

The compiler only reports contradictions it can prove (here, `> 0.0` and `< 0.0` on the same value). A contradiction it can't prove shows up as a runtime contract violation instead.

## Type Inference

### Local Variable Inference

```blueprint
class Example {
    public void demonstrateInference() {
        // Type inferred from initializer
        var number = 42;           // Inferred as i32
        var price = 19.99;         // Inferred as f64
        var name = "Alice";        // Inferred as str
        var list = new ArrayList<str>(); // Inferred as ArrayList<str>
        
        // Array inference
        var numbers = {1, 2, 3};   // Inferred as i32[]
        var mixed = {1, 2.5};      // Inferred as f64[]: the literal 1 takes type f64
        var ratio = 1/3;           // Inferred as fr64: exact constant
        var parts = {1/2, 1/3};    // Inferred as fr64[]
        var bad = {1, "one"};      // Error: Cannot infer common type
    }
}
```

> **Note**: Error messages shown in this documentation are not finalized, as the language implementation is not complete yet.

### Generic Type Inference

```blueprint
class GenericExample {
    public void demonstrateGenericInference() {
        List<str> names = new ArrayList<>();  // <> inferred as <str>
    }
}
```

## Null Safety

References are **non-null by default**. Only a nullable type, written `T?`, can hold `null`, and the compiler checks this everywhere:

```blueprint
str name = "Ada";
str? nickname = null;        // OK: nullable
// str missing = null;       // COMPILE ERROR: str is not nullable

u32 a = name.length;         // OK
// u32 b = nickname.length;  // COMPILE ERROR: nickname may be null
```

So contracts never need `requires: x != null` for ordinary parameters. That is guaranteed by the type. Null checks only appear for `T?` values:

```blueprint
blueprint FileSystem {
    public pure fileExists(filename) {
        input: filename: str;
        output: bool;
    }

    public readFile(filename) {
        input: filename: str;
        output: str?;                                   // null when the file doesn't exist
        ensures: (readFile == null) <==> (!fileExists(filename));
    }
}
```

### Working with nullable values

```blueprint
str? content = files.readFile("config.txt");

// 1. Null test: content is narrowed to str inside the branch
if (content != null) {
    DefaultLogger.log(content.length);
}

// 2. Safe navigation: the result is null if content is null
u32? length = content?.length;

// 3. Fallback value
str text = content ?? "";
```

`T` widens implicitly to `T?`. Going from `T?` to `T` needs a null test, `??`, or a cast `(T) x`, which asserts that `x` is not null: a null value is a contract violation.

Rules in detail:

- **Narrowing.** A null test narrows local variables, parameters and `final` fields, until they are assigned again. Ordinary fields are not narrowed, because another method or thread could change them between the test and the use: copy the field into a local first.
  - The test can be part of a condition: `x != null && x > 0` narrows `x` on the right of `&&`, `x == null || x > 0` on the right of `||`, and `!(x == null)` like `x != null`.
  - After an `if`, a variable stays narrowed if it is narrowed at the end of every branch that gets there, so `if (x == null) { return; }` narrows `x` after it. So does `if (x == null) { x = 0; }`.
  - Assigning a value that can't be null narrows the variable, and assigning one that may be null ends the narrowing. A declaration counts as an assignment: after `i32? n = 1;`, `n` is narrowed.
  - A loop narrows by its condition inside its body, and after the loop when only the condition ends it (it has no `break`): `while (x == null) { x = next(); }` narrows `x` after the loop. A variable that a loop or `switch` assigns isn't narrowed inside it, since a later pass may follow the assignment.
- **Needless checks.** `?.`, `??` and a null test on a value that can't be null are compile errors, also when narrowing showed that it can't be: the check would never find null.
- **Equality.** `==` on two nullable values is lifted: two nulls are equal, a null and a non-null value are not, and two non-null values are compared with `T`'s `==`. Ordering is never lifted: `a?.count > 5` is a compile error. Write `(a?.count ?? 0) > 5`.
- **Results of `?.` and `??`.** `a?.f` has the type of `f` made nullable: `T?` both for a field of type `T` and for one of type `T?`. `a ?? b` is a `T` when `b` can't be null, and a `T?` when it can. A call through `?.` as a statement, `a?.close();`, calls nothing when `a` is null.
- **Fields.** A field without an initializer starts with its type's [zero value](stdlib.md#zero-values). A field whose type has none (a non-null type that implements neither `Zero` nor `Fresh`) must be assigned by the end of every constructor.

So far, `final` fields and the cast `(T) x` don't exist yet, and the lifted `==` isn't defined for `str?`, like `==` for `str`, nor for nullable fractional values. A field can't be assigned through `?.` (`a?.f = v`): test `a` for null first.

## Type Casting and Checking

### Testing for Blueprints

Two tests check whether a type supports a blueprint:

```blueprint
// Type test: decided per instantiation at compile time, narrows T
if (T implements Ord<self>) { ... }

// Value test: decided at runtime on the value's class; works on boxed primitives
Object o = 42;
bool isInt  = o instanceof i32;          // true
bool canAdd = o instanceof Sum<self>;    // true: i32 implements Sum<self>
```

Only a type test can make an operator usable, because operators dispatch on static types. See [Testing for Operations](operators.md#testing-for-operations).

### Value Conversions

Converting between unrelated types, such as `(i32) total` or `(Point2) p3`, is an operation declared with `Cast<T>` and `Widen<T>`. Lossless widenings like `i32` to `i64` happen implicitly, and everything else needs an explicit cast whose contract states what it does. See [Conversions](operators.md#conversions-castt-and-wident).

### Safe Casting (Class Hierarchies)

```blueprint
class Animal { }
class Dog : Animal {
    public void bark() { }
}

class Example {
    public void demonstrateCasting() {
        Animal animal = new Dog();
        
        // Type checking
        if (animal instanceof Dog) {
            Dog dog = (Dog) animal;  // Safe cast
            dog.bark();
        }
        
        // Alternative safe cast
        Dog? maybeDog = animal as Dog;  // Returns null if cast fails
        maybeDog?.bark();

        Cat cat = (Cat) animal;         // BluePrintException: animal is a Dog, not a Cat
    }
}
```

A downcast `(Dog) animal` that fails is a contract violation, like a cast `(i8) 1000` that is out of range: the caller could have tested with `instanceof` or used `as`. There is no `ClassCastException`.

Rules in detail:

- **Null.** `x instanceof Dog` is false when `x` is null, so it also narrows a nullable `x` to non-null where it is true. `x as Dog` gives null for null. `(Dog) x` on a null `x` is a contract violation, and so is `(T) x` on any null `T?` value: `(i64) count` on an `i32?` asserts that `count` isn't null, then widens it.
- **Needed tests only.** `instanceof`, `as` and a downcast test something only when the class is a subclass of the operand's class. For the operand's own class or a superclass, the answer is known, and the test is a compile error (use `!= null` for a nullable operand). So is a class unrelated to the operand's, which an object of it never is. `(Animal) dog` isn't needed, since a `Dog` already is an `Animal`. On a `Dog?` it is the null assertion.
- **Syntax.** `(Name) x` is a cast when an operand follows the parentheses, as in `(Dog) animal` or `(Dog) (a ?? b)`. With an operator after them, as in `(a) - b`, the parentheses only group.

So far, `instanceof` and `as` only test classes: not blueprints, primitive types or boxed values.

## Ranges and Iteration

`for (x : xs)` loops and `forall x in xs` quantifiers work on any value that implements `Iterable<T>` from `std.core`:

```blueprint
blueprint Iterable<T> {
    public iterator() {
        output: Iterator<T>;
    }
}

blueprint Iterator<T> {
    public pure hasNext() {
        output: bool;
    }

    public next() {
        output: T;
        requires: hasNext();
    }
}
```

Arrays, `str` (by character) and every collection implement `Iterable`. A **range** `a..b` (excluding `b`) or `a..=b` (including `b`) is a `Range<T>`, which is `Iterable<T>` for every `T : Step & Ord<self>`: the integer types and `char`, and your own types with `++` and an order.

```blueprint
for (u32 i : 0..10) { ... }            // 0 to 9
for (char c : 'a'..='z') { ... }       // the alphabet
Range<i32> r = -5..5;                  // a value like any other
bool hit = r.contains(3);              // true
```

A range with `b < a` is empty. Iterating does not copy: changing a collection while a `for` loop runs over it is a contract violation of its iterator.
