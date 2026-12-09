# Syntax

BluePrint uses C-style syntax with familiar constructs from languages like Java and C++. This section covers the basic language syntax elements - for more detailed information on specific features, see their dedicated sections.

## Comments

```blueprint
// Single-line comment

/*
   Multi-line comment
   can span multiple lines
*/

/**
 * Documentation comment
 * Used for generating documentation
 */
```

## Variables and Declarations

### Variable Declaration

```blueprint
// Basic variable declaration
i32 x = 10;
str name = "Blueprint";
bool isActive = true;

// Type inference (optional) - use sparingly
var count = 42;        // inferred as i32
var message = "Hello"; // inferred as str

// Several variables of one type in one declaration
i32 a = 10, b = 3;
```

Assignment (`=`, `+=`, ...) is a **statement**, not an expression: `x = y = 0;` and `if (x = 5)` are compile errors. `++` and `--` are expressions (see [Derived Operators](operators.md#derived-operators)).

> **Best Practice**: The `var` keyword is provided as a backup for complex generic types like `Mutex<Lock<Array<List<Map<str, List<Lock<Set<str>>>>>>>>` where explicit typing becomes unwieldy. Avoid using `var` for simple types like `List<str>` where the type is clear and concise.

### Constants

```blueprint
final i32 MAX_SIZE = 100;
final str APP_NAME = "Blueprint Compiler";

// Best practice: final variables should use FULL_CAPS_SNAKE_CASE
final i32 DEFAULT_BUFFER_SIZE = 4096;
final str DATABASE_CONNECTION_STRING = "jdbc:postgresql://localhost:5432/mydb";
```

> **Best Practice**: While not required by the compiler, final variables should be named using FULL_CAPS_SNAKE_CASE for better readability and consistency.

## Basic Types and Literals

### Primitive Type Literals
```blueprint
// Integer literals take the declared type if the value fits
i32 regularInt = 42;
i64 bigInt = 123456;
u8 small = 250;
// u8 tooBig = 300;     // COMPILE ERROR: 300 does not fit in u8
u32 mask = 0xFF;        // Hexadecimal
u8 bits = 0b1010;       // Binary

// Floating point literals
f32 price = 19.99;
f64 precise = 3.14159;

// Fraction literals: constant expressions are evaluated exactly
fr64 half = 1/2;
fr64 third = 1/3;
// i32 bad = 7/2;       // COMPILE ERROR: 7/2 is not an integer

// Other literals
bool flag = true;
char letter = 'A';
char newline = '\n';
char smile = '\u{1F600}';   // any Unicode scalar value
str text = "Hello World";
```

Literals have no suffixes (`10u`, `2.5f` don't exist): a literal takes the type its context expects. Without a declared type (`var`, `Object`, a generic parameter), an integer is `i32` (or `i64`/`u64` if it doesn't fit), a non-integer constant like `1/3` is `fr64`, and a decimal literal is `f64`. See [Numeric literals](operators.md#numeric-literals).

### Array and Collection Literals
```blueprint
// Fixed-size arrays
i32[] numbers = {1, 2, 3, 4, 5};
str[] names = {"Alice", "Bob", "Charlie"};

// Arrays of a given length
i32[] zeros = new i32[10];          // types with a zero value start with it
str[] blanks = new str[10];         // "" in every slot
str?[] slots = new str?[10];        // nullable elements start as null
Wallet[] wallets = new Wallet[10](w); // types without a zero value need a fill value

// Dynamic collections (requires import)
List<i32> intList = new ArrayList<i32>();
Map<str, i32> nameToAge = new HashMap<str, i32>();
```

`new T[n]` without a fill value is only allowed when `T` has a zero value: it implements `Zero` (the numeric types, `bool`, `char` and `str` do) or `Fresh`, or it is a nullable type `T?` (`null`). See [Arrays](types.md#arrays) and [Zero values](stdlib.md#zero-values).

## Operators

Operators are not built into the language. Each one is shorthand for a static method required by an **operation blueprint**: `a + b` calls `sumL(a, b)` from `Sum<T>`, `a < b` uses `cmpL(a, b)` from `Ord<T>`, and so on. Primitive types are real types that declare these blueprints (`primitive i32 : Sum<self>, ...`), so the examples below work out of the box. Your own classes can implement the same blueprints. See [Operations](operators.md) for the full system.

### Arithmetic Operators
```blueprint
i32 a = 10, b = 3;
i32 sum = a + b;        // Addition: 13
i32 diff = a - b;       // Subtraction: 7
i32 product = a * b;    // Multiplication: 30
i32 quotient = a / b;   // Division: 3
i32 remainder = a % b;  // Modulo: 1

a++;                    // Get and increment
++a;                    // Increment and get
sum--;                  // Get and decrement
--sum;                  // Decrement and get
```

Integer division truncates toward zero and `%` takes the sign of the left operand. Overflow and division by zero are contract violations, not silent wrap-around. See [Arithmetic Semantics](operators.md#arithmetic-semantics).

### Bitwise Operators
```blueprint
u32 flags = 0b1010;
u32 masked = flags & 0xF;   // AND
u32 merged = flags | 0x1;   // OR
u32 toggled = flags ^ 0x2;  // XOR
u32 inverted = ~flags;      // NOT
u32 shifted = flags << 2;   // Shift left
u32 back = shifted >> 2;    // Shift right (arithmetic for signed types)
```

### Comparison Operators
```blueprint
bool equal = (a == b);     // Equality
bool notEqual = (a != b);  // Inequality
bool less = (a < b);       // Less than
bool greater = (a > b);    // Greater than
bool lessEq = (a <= b);    // Less than or equal
bool greaterEq = (a >= b); // Greater than or equal
```

### Logical Operators
```blueprint
bool result = (a > 0) && (b > 0);  // Logical AND
bool result2 = (a < 0) || (b < 0); // Logical OR
bool result3 = !(a == b);          // Logical NOT
bool both = check1() & check2();   // Non-short-circuit AND: both calls run
bool implies = (a > 0) ==> (b > 0); // Implication: false only if a > 0 and b <= 0
bool same = (a > 0) <==> (b > 0);  // Equivalence
```

`&&` and `||` short-circuit and only accept `bool`. They are among the few operators that cannot be defined for other types. `==>` and `<==>` are mostly used in [contracts](blueprints.md), but are ordinary `bool` operators that work anywhere.

### Concatenation
```blueprint
i32[] joined = {1, 2} + {3};       // Arrays implement Sum<self>: {1, 2, 3}
str greeting = "Hello, " + name;   // str implements Sum<self>
str line = "Total: " + 42;         // str + any Printable value
```

### Conversions
```blueprint
i32 count = 300;
i64 big = count;                   // Implicit: i32 widens losslessly to i64
f64 ratio = count / 7.0;           // count widens to f64 for the division
i8 small = (i8) (count / 3);       // Explicit: narrowing must be written as a cast
// i8 bad = count;                 // COMPILE ERROR: i32 does not widen to i8
```

Only lossless conversions are implicit. Every other conversion is an explicit cast whose contract says what it does. See [Conversions](operators.md#conversions-castt-and-wident).

### Null Handling
```blueprint
str? maybe = find("key");          // Only T? can be null
u32? len = maybe?.length;          // Safe navigation
str value = maybe ?? "default";    // Fallback when null
```

### User-Defined Operations
```blueprint
class Vec2 : Sum<self> {
    public f64 x, y;

    public static self sumL(self l, self r) {
        return new Vec2(l.x + r.x, l.y + r.y);
    }
}

Vec2 c = a + b;   // Vec2.sumL(a, b)
```

## Operator Precedence

From highest to lowest. Operators on one line have the same precedence.

| Level | Operators | Associativity |
|-------|-----------|---------------|
| 1 | `a.b`, `a?.b`, `a[i]`, `f(x)`, `a++`, `a--` | left |
| 2 | `-a`, `!a`, `~a`, `++a`, `--a`, `(T) a`, `await a`, `new T(...)` | right (prefix) |
| 3 | `a as T` | left |
| 4 | `*`, `/`, `%` | left |
| 5 | `+`, `-` | left |
| 6 | `<<`, `>>` | left |
| 7 | `&` | left |
| 8 | `^` | left |
| 9 | `\|` | left |
| 10 | `..`, `..=` | none |
| 11 | `??` | right |
| 12 | `<`, `<=`, `>`, `>=`, `instanceof`, `implements` | none |
| 13 | `==`, `!=` | none |
| 14 | `&&` | left |
| 15 | `\|\|` | left |
| 16 | `==>`, `<==>` | `==>` right; `<==>` none |
| 17 | `? :` | right |
| 18 | `(params) => body` (lambda) | right |

"None" means the operators can't be chained without parentheses: `a < b < c`, `a == b == c` and `a <==> b ==> c` are compile errors. Unlike C, the bitwise operators bind tighter than comparisons, so `flags & MASK == 0` means `(flags & MASK) == 0`. `??` binds tighter than comparisons, so `count ?? 0 > 5` means `(count ?? 0) > 5`.

Assignments are statements and so have no precedence. Precedence never depends on the operand types: `a + b * c` parses the same for `i32` and for `Vec2`.

## Basic Control Flow

### Conditional Statements
```blueprint
if (condition) {
    // code block
} else if (anotherCondition) {
    // code block  
} else {
    // code block
}
```

### Loops
```blueprint
// For loop
for (u32 i = 0; i < 10; i++) {
    // loop body
}

// Enhanced for loop: anything Iterable, including arrays
for (i32 item : array) {
    // iterate over array
}

// Range loop: 0..10 excludes 10, 0..=10 includes it
for (u32 i : 0..10) {
    // i = 0, 1, ..., 9
}

// While loop
while (condition) {
    // loop body
}
```

### Switch Statement
```blueprint
switch (value) {
    case 1:
        // code
        break;
    case 2:
        // code
        break;
    default:
        // default case
        break;
}
```

`switch` works on integer, `char` and `str` constants and falls through like C. `match` works on types and constants and never falls through. See [Control Flow](control-flow.md).

## Class Declarations

### Basic Class Syntax

```blueprint
class ClassName : SuperClass, BlueprintName1, BlueprintName2 {
    // Field declarations (private if no modifier is given)
    private Type fieldName;
    
    // Constructor
    public ClassName(Type param) {
        this.fieldName = param;
    }
    
    // Method implementations
    public ReturnType methodName(Type param) {
        // implementation
        return value;
    }
}
```

A class extends at most one other class (implicitly `Object`) and can implement any number of blueprints. The superclass, if any, must come **first** in the `:` list. A class that leaves a blueprint method unimplemented must be declared `abstract`, and cannot be instantiated. Any other class can be declared `abstract` too, so that only its subclasses are created. There are no `abstract` methods: the unimplemented methods are the ones its blueprints specify.

- **Visibility.** Members without an access modifier are `private`. `protected` members can also be used in subclasses. Methods that implement a blueprint method are `public`, like the blueprint method.
- **Constructors.** A constructor first runs the superclass's constructor: `super(args);` as its first statement, or else the superclass's constructor without arguments, which it must then have. The arguments of `super(...)` can't use `this`, because the object isn't set up yet. The field initializers run next, then the rest of the body. A class without a constructor has an implicit one without parameters, which works the same way.
- **Inherited members.** A subclass inherits every field and method, static ones included, but private members can only be used by the class that declares them. A subclass can't declare a field with the name of an inherited one. `super.method(args)` calls the superclass's method, without dispatch.
- **Dispatch.** All instance methods are virtual: a call through a `Shape` reference runs the override of the object's class, even while a superclass's constructor runs (the subclass's fields then still hold their zero values). An override has the same parameter and return types as the method it overrides, and is at least as accessible. A method overrides the inherited method with its name and parameter types; with other parameter types it is an overload. Private and static methods are never overridden: a subclass can't declare a method with their name and parameter types. A `final` method cannot be overridden and a `final` class cannot be extended. An override of a `pure` method must itself be `pure`.
- **Overloading.** A class may have several methods with the same name and different parameter types, and several constructors. Inherited methods are candidates too. A call picks an exact match first. Otherwise it picks among the overloads each argument reaches with one lossless widening (an object of a subclass counts as one widening) the most specific one: the one whose parameter types each widen to those of every other candidate. An `i16` argument picks `f(i32)` over `f(f64)`, and a `Dog` picks `f(Dog)` over `f(Animal)`. Without a single most specific candidate (a `u32` for `f(i64)` and `f(f64)`, which don't widen to each other), the call is ambiguous and a compile error. A literal argument has its default type for an exact match (`i32`, `f64`, ...), and reaches any type its value fits with a widening.
- **Parameters.** There are no default parameter values, named arguments or varargs. Pass an array instead of varargs: `ArrayList.of({1, 2, 3})`.

### Class with Multiple Inheritance

```blueprint
class Shape : Drawable, Movable {
    private f64 posX, posY;
    
    public void draw() {
        // Drawing implementation
    }
    
    public void move(f64 x, f64 y) {
        this.posX = x;
        this.posY = y;
    }
}
```

## Reserved Keywords

Core language keywords include:

**Declaration keywords**: `blueprint`, `class`, `abstract`, `implement`, `primitive` (standard library only), `var`, `enum` (reserved)  
**Modifiers**: `public`, `private`, `protected`, `static`, `final`  
**Blueprint contracts**: `input`, `output`, `requires`, `ensures`, `default`, `throws`, `invariant`, `pure`, `overload`, `old`, `forall`, `exists`  
**Control flow**: `if`, `else`, `while`, `for`, `in`, `do`, `switch`, `case`, `match`, `break`, `continue`, `return`  
**Modules**: `import`, `export`, `from`, `bundle`  
**Exception handling**: `try`, `catch`, `finally`, `throw`  
**Type keywords**: `i8`, `i16`, `i32`, `i64`, `u8`, `u16`, `u32`, `u64`, `f32`, `f64`, `fr32`, `fr64`, `bool`, `char`, `str`, `void`, `self`  
**Literals**: `true`, `false`, `null`  
**Object operations**: `new`, `this`, `super`  
**Type tests**: `instanceof`, `implements`, `as`, `when`  
**Concurrency**: `async`, `await`, `synchronized`, `lockfree`, `volatile`

Contract keywords stay reserved everywhere: a parameter or variable cannot be named `input`, `output`, `default` and so on.

For detailed information on types, see [Type System](types.md). For blueprint contracts, see [Blueprint Specifications](blueprints.md). For operators and `self`, see [Operations](operators.md). For concurrency features, see [Concurrency](concurrency.md). For exception handling, see [Exception Handling](exceptions.md).
