# Operations

BluePrint has no hard-wired operators. Every operator (`+`, `-`, `*`, `==`, `<`, `[]`, ...) is shorthand for a call to a **static method** required by an **operation blueprint**. A type supports `a + b` because it implements the operation blueprint for `+`, and for the same reason it can be used in generic code that needs `+`.

Operation blueprints are typeclasses written as ordinary [blueprints](blueprints.md). They use inheritance, generics and contracts the same way every other blueprint does. The language's object-oriented core stays the same. Operations are a way to describe *what can be done with a type* without making it an instance method.

```blueprint
class Vec2 : Sum<self>, Mul<f64> {
    public f64 x, y;

    public Vec2(f64 x, f64 y) { this.x = x; this.y = y; }

    public static self sumL(self l, self r) {
        return new Vec2(l.x + r.x, l.y + r.y);
    }

    public static self mulL(self l, f64 r) { return new Vec2(l.x * r, l.y * r); }
    public static self mulR(f64 l, self r) { return new Vec2(l * r.x, l * r.y); }
}

Vec2 a = new Vec2(1.0, 2.0);
Vec2 b = new Vec2(3.0, 4.0);
Vec2 c = a + b;         // Vec2.sumL(a, b)
Vec2 d = 2.0 * a;       // Vec2.mulR(2.0, a)
Vec2 e = a * 0.5;       // Vec2.mulL(a, 0.5)
```

## Anatomy of an Operation Blueprint

A binary operator is described by three blueprints: one for each side the implementing type can appear on, and a composite that combines both.

```blueprint
// self is on the LEFT:   self + T
blueprint SumL<T, R = self> {
    public static pure sumL(l, r) {
        input:
            l: self,
            r: T;
        output: R;
    }
}

// self is on the RIGHT:  T + self
blueprint SumR<T, R = self> {
    public static pure sumR(l, r) {
        input:
            l: T,
            r: self;
        output: R;
    }
}

// Composite: self can be on either side
blueprint Sum<T, R = self> : SumL<T, R>, SumR<T, R> { }
```

### The `self` type

`self` is a type keyword that stands for **the type implementing the blueprint**. It is unrelated to `this`, which is the *instance* a method is called on:

| Keyword | Meaning | Available in |
|---------|---------|--------------|
| `this` | The current object | Instance methods |
| `self` | The implementing type | Blueprints, classes, `implement` blocks |

In `class Vec2 : Sum<self>`, `self` is `Vec2`. In `implement Sum<self> for T[]`, `self` is `T[]`.

`self` is bound **where the implementation is declared** and is not rebound in subclasses (see [Inheritance](#inheritance-and-static-dispatch)).

### Operations are `pure`

Every operation method is declared [`pure`](blueprints.md#pure-methods): it has no side effects. The one exception is `indexSet` (`c[k] = v`), whose purpose is to change the container. Two things follow:

- **Every implementation is checked for purity.** A `sumL` that logs, or that changes one of its operands, is a compile error.
- **Operators can be used in contracts**, as can every pure method built from them, such as a generic `arraySum`.

Derived forms such as `a += b` and `a++` assign to a variable, but the assignment happens in the calling code. The operation itself (`a + b`, `succ(a)`) stays pure.

Because pure methods may not `throw`, an operation that cannot produce a result (integer overflow, division by zero, an index out of range) states this as a **precondition**. Breaking it is a contract violation (`BluePrintException`), like any other bug. See [Arithmetic Semantics](#arithmetic-semantics).

### Function style: operations are `static`

Operation methods take every operand as an explicit parameter and have no `this`. Both sides of `l + r` are plain arguments, so the left and right operand are symmetric. It also means a type can describe operations where it is only the *right-hand* operand, which an instance method cannot do.

### The result type `R`

Every operation blueprint that produces a value has a result type parameter `R`. For arithmetic `R` defaults to `self`, so the common case stays short:

```blueprint
class Money : Sum<self> { ... }            // Money + Money  -> Money
class Money : Mul<i32> { ... }             // Money * i32, i32 * Money -> Money
class Duration : Sub<self> { ... }         // Duration - Duration -> Duration
class Instant : SubL<self, Duration> { ... }  // Instant - Instant -> Duration
```

Comparison blueprints fix their result to `bool`. Indexing takes the element type as a parameter (see the [catalogue](#operator-catalogue)).

### Symmetric operations: `Sum<self>`

When `T` is `self`, `SumL<self>` and `SumR<self>` require the **same** signature, `sumL(self l, self r)`, so implementing `sumL` satisfies both. This is not an assumption that the operation commutes: string concatenation implements `Sum<self>` and is not commutative. The left-hand and right-hand variants of a same-type operation are simply the same method.

When `T` is another type, both methods must be written, because `Money * 3` and `3 * Money` have different parameter orders:

```blueprint
class Money : Sum<self>, Mul<i32> {
    private i64 cents;

    public static self sumL(self l, self r) { return new Money(l.cents + r.cents); }

    public static self mulL(self l, i32 r)  { return new Money(l.cents * r); }
    public static self mulR(i32 l, self r)  { return new Money(l * r.cents); }
}
```

A type that only needs one side implements only that side: `class Path : DivL<str>` allows `path / "file.txt"`, but not `"file.txt" / path`.

## Resolution Rules

The compiler rewrites every operator expression to a static call. For `a + b`, where `A` is the static type of `a` and `B` is the static type of `b`:

1. If `A` implements `SumL<T, R>` where `B` is `T` or a subtype of `T`, the expression is `A.sumL(a, b)` with type `R`.
2. Otherwise, if `B` implements `SumR<T, R>` where `A` is `T` or a subtype of `T`, the expression is `B.sumR(a, b)` with type `R`.
3. Otherwise, if `A : Widen<B>`, `a` is converted to `B` and lookup restarts for `(B, B)`. If instead `B : Widen<A>`, `b` is converted to `A`. See [Widening during lookup](#widening-during-lookup).
4. Otherwise it is a compile error.

An operand that is an **untyped constant** (a literal, or an expression of literals only, see [Numeric literals](#numeric-literals)) first takes the other operand's type, if its value fits that type exactly. Only otherwise does it take its default type. So with `u8 x`, `x + 1` is `u8 + u8`, and `x + 300` is `u8 + i32`, which widens `x` to `i32` in step 3.

The **left operand has priority**. A right-hand implementation is only used when the left-hand type has nothing to say about the right-hand type. When several implementations match in one step (for example `str : Sum<self>` and `str : Sum<Printable>` for `"a" + "b"`), the one with the most specific `T` wins.

```blueprint
i32 n = 3;
Money m = new Money(500);

Money x = m * n;   // Money : MulL<i32>  -> Money.mulL(m, n)
Money y = n * m;   // i32 has no MulL<Money>, Money : MulR<i32> -> Money.mulR(n, m)
Money z = m * m;   // COMPILE ERROR: no MulL<Money> on Money, no MulR<Money> on Money
```

```
Error: No operation '*' for (Money, Money)
  Looked for: Money : MulL<Money>
              Money : MulR<Money>
  Location: billing.bp:14:15
  Suggestion: Implement Mul<self> on Money, or MulL<Money> to allow only this order
```

> **Note**: Error messages shown in this documentation are not finalized, as the language implementation is not complete yet.

### Widening during lookup

Only one kind of conversion ever happens during lookup: a **lossless widening** of one operand to the other operand's type (step 3). It happens in one step, and the compiler never searches for a third, common type:

```blueprint
i32 a = 2;  f64 x = 0.5;  i8 s = 1;  u16 w = 7;

f64 r1 = a + x;      // i32 : Widen<f64>  -> (f64) a + x
fr64 r2 = 1/2 + a;   // i32 : Widen<fr64> -> exact fraction 5/2
i32 r3 = s + w;      // COMPILE ERROR: i8 and u16 don't widen into each other
i32 r4 = (i32) s + (i32) w;   // OK: the common type is written out
```

A mixed operation that is not lossless, such as `fr64 + f64 -> f64`, is declared explicitly as an operation instead (see [Built-in Types](#built-in-types)). All conversion rules are described in [Conversions](#conversions-castt-and-wident).

### Inheritance and static dispatch

Operations are resolved on **static** types at compile time. They are not virtual. Lookup walks up the class hierarchy of the static type, and the nearest implementation wins:

```blueprint
class Animal : Sum<self> {
    public static self sumL(self l, self r) { return new Herd(l, r); }  // self = Animal
}
class Dog : Animal { }

Dog rex = new Dog();
Dog fido = new Dog();
Animal pair = rex + fido;   // Animal.sumL(rex, fido) : Animal (not Dog)
```

Because `self` is bound to `Animal` at the declaration, `rex + fido` has type `Animal`. If `Dog` needs `Dog + Dog -> Dog`, it implements `Sum<self>` itself, which then shadows the inherited one.

To get runtime polymorphism, delegate to a virtual instance method from inside the static operation:

```blueprint
class Shape : Sum<self> {
    public static self sumL(self l, self r) { return l.unionWith(r); }   // unionWith is virtual
}
```

## Operator Catalogue

### Binary arithmetic

| Operator | Composite | Left / Right | Methods |
|----------|-----------|--------------|---------|
| `a + b` | `Sum<T, R = self>` | `SumL`, `SumR` | `sumL(self l, T r)`, `sumR(T l, self r)` |
| `a - b` | `Sub<T, R = self>` | `SubL`, `SubR` | `subL`, `subR` |
| `a * b` | `Mul<T, R = self>` | `MulL`, `MulR` | `mulL`, `mulR` |
| `a / b` | `Div<T, R = self>` | `DivL`, `DivR` | `divL`, `divR` |
| `a % b` | `Mod<T, R = self>` | `ModL`, `ModR` | `modL`, `modR` |

### Unary

| Operator | Blueprint | Method |
|----------|-----------|--------|
| `-a` | `Neg<R = self>` | `neg(self v) -> R` |
| `!a` | `Not<R = self>` | `not(self v) -> R` |
| `~a` | `BitNot<R = self>` | `bitNot(self v) -> R` |
| `++a`, `a++` | `Step` | `succ(self v) -> self` |
| `--a`, `a--` | `Step` | `pred(self v) -> self` |

### Bitwise

| Operator | Composite | Left / Right | Methods |
|----------|-----------|--------------|---------|
| `a & b` | `BitAnd<T, R = self>` | `BitAndL`, `BitAndR` | `bitAndL`, `bitAndR` |
| `a \| b` | `BitOr<T, R = self>` | `BitOrL`, `BitOrR` | `bitOrL`, `bitOrR` |
| `a ^ b` | `BitXor<T, R = self>` | `BitXorL`, `BitXorR` | `bitXorL`, `bitXorR` |
| `a << n` | `Shl<T, R = self>` | `ShlL`, `ShlR` | `shlL`, `shlR` |
| `a >> n` | `Shr<T, R = self>` | `ShrL`, `ShrR` | `shrL`, `shrR` |

All integer types implement the bitwise blueprints. `>>` is an arithmetic shift for signed types and a logical shift for unsigned types. Shifting by a negative amount or by at least the bit width is a contract violation. `bool` implements `BitAnd`, `BitOr` and `BitXor` as the **non-short-circuit** forms of `&&`, `||` and `!=`: both operands are always evaluated.

### Equality and ordering

| Operator | Composite | Left / Right | Methods |
|----------|-----------|--------------|---------|
| `a == b` | `Eq<T>` | `EqL`, `EqR` | `eqL(self l, T r) -> bool`, `eqR(T l, self r) -> bool` |
| `a < b`, `a <= b`, `a > b`, `a >= b` | `Ord<T>` | `OrdL`, `OrdR` | `cmpL(self l, T r) -> i32`, `cmpR(T l, self r) -> i32` |

`cmpL`/`cmpR` return a negative number, zero, or a positive number. `OrdL<T>` extends `EqL<T>`, and its contract ties the two together:

```blueprint
blueprint OrdL<T> : EqL<T> {
    public static pure cmpL(l, r) {
        input:
            l: self,
            r: T;
        output: i32;
        ensures: (cmpL == 0) <==> (l == r);
    }
}
```

#### Every type has `==`

`Object`, the root class of every type, declares `Eq<self>` as **reference equality**: two references are equal when they point to the same object. `==` is the only operation every type is guaranteed to have.

```blueprint
class Object : Eq<self> { ... }   // eqL(l, r): l and r are the same object
```

A class that wants **value equality** implements `Eq<self>` itself, which shadows `Object`'s through the normal [inheritance rule](#inheritance-and-static-dispatch). Primitives, `str` and arrays all declare value equality. Because operations are static methods, **identity** stays available even for a class that defines value equality, by calling `Object`'s implementation by name:

```blueprint
class Money : Eq<self> { ... }            // value equality on cents

Money a = new Money(500);
Money b = new Money(500);
bool same  = a == b;                      // true: Money.eqL compares values
bool ident = Object.eqL(a, b);            // false: different objects

Object o1 = a;
Object o2 = b;
bool viaObject = o1 == o2;                // false: static type Object -> reference equality
```

The last line follows from [static dispatch](#inheritance-and-static-dispatch): through a variable of static type `Object`, `==` means identity.

Two references can only be compared when one's class is the other's or a subclass of it. Otherwise they can never be the same object, so `square == person` is a compile error; compare `(Object) square == (Object) person` if that is really meant. `typeName()` gives the name of the class of the object itself, not of the reference: `((Shape) new Cube()).typeName()` is `"Cube"`.

### Indexing

| Operator | Blueprint | Method |
|----------|-----------|--------|
| `c[k]` | `Index<K, V>` | `index(self c, K k) -> V` |
| `c[k] = v` | `IndexSet<K, V>` | `indexSet(self c, K k, V v) -> void` |

Indexing has no left/right variants: the container is always on the left. `indexSet` is the only operation method that is not `pure`.

## Derived Operators

Some operators are not separate blueprints. The compiler rewrites them in terms of the ones above:

| Expression | Rewritten as | Requires |
|------------|--------------|----------|
| `a != b` | `!(a == b)` | `==` resolves for `(A, B)` |
| `a < b` | `cmp(a, b) < 0` | `Ord` resolves for `(A, B)` |
| `a <= b` | `cmp(a, b) <= 0` | same |
| `a > b` | `cmp(a, b) > 0` | same |
| `a >= b` | `cmp(a, b) >= 0` | same |
| `a += b` | `a = a + b` | `+` resolves for `(A, B)` with a result assignable to `A` |
| `a -= b`, `a *= b`, `a /= b`, `a %= b` | `a = a op b` | same pattern |
| `a &= b`, `a \|= b`, `a ^= b`, `a <<= b`, `a >>= b` | `a = a op b` | same pattern |
| `a++` / `++a` | `a = A.succ(a)` | `A : Step` |
| `a--` / `--a` | `a = A.pred(a)` | `A : Step` |

Here `cmp(a, b)` stands for `cmpL` or `cmpR`, chosen by the [resolution rules](#resolution-rules). Because `a += b` needs the result to be assignable back to `a`, `i32 x; x += 1.5;` is a compile error even though `x + 1.5` is valid (it is an `f64`).

Two details of the rewrites:

- **Value of `++`/`--`.** `++a` evaluates to the new value, `a++` to the old one. Both are expressions.
- **Single evaluation.** In compound assignments, the target's sub-expressions are evaluated once: `c[next()] += v` calls `next()` once, then performs `c.index` and `c.indexSet` with the same key.

## Operators That Cannot Be Defined

These operators have fixed meaning and no operation blueprint:

| Operator | Reason |
|----------|--------|
| `&&`, `\|\|` | Short-circuit evaluation; operands and result are always `bool` |
| `==>`, `<==>` | Implication and equivalence on `bool` (`a ==> b` short-circuits like `!a \|\| b`). Usable anywhere, not only in contracts |
| `??` | Null coalescing; the right operand is only evaluated if the left one is `null` |
| `a..b`, `a..=b` | Range construction, see [Ranges](types.md#ranges-and-iteration) |
| `=` | Assignment is reference/value binding, not an operation |
| `.`, `?.` | Member access and safe navigation |
| `? :` | Conditional evaluation |
| `instanceof`, `as`, downcasts `(Dog) animal` | Part of the type system (see [Type Casting](types.md#type-casting-and-checking)). Value conversions such as `(i32) x` are operations: see [Conversions](#conversions-castt-and-wident) |
| `==` on `null` | `x == null` and `x != null` are null tests, only allowed when `x` is nullable (`T?`) |

## Built-in Types

Primitive types are **real types**. They are declared like classes, with their operations in their header, so they follow exactly the same rules as your own classes: their operations are intrinsic, no import is ever needed, and nothing about `i32` is special to the type checker. The declarations live in `std.core` and use the standard-library-only `primitive` keyword, which means "a built-in type whose representation the compiler defines". Numbers, `bool` and `char` are raw machine values; `str` and arrays are heap values managed by the runtime. Each arithmetic operation of a numeric primitive lowers to a single LLVM instruction plus the checks its contract requires (see [Arithmetic Semantics](#arithmetic-semantics)).

```blueprint
// std.core (conceptual excerpt)
primitive i32 : Sum<self>, Sub<self>, Mul<self>, Div<self>, Mod<self>, Neg, Step,
                BitAnd<self>, BitOr<self>, BitXor<self>, BitNot,
                Shl<u32>, Shr<u32>,
                Ord<self>, Ord<i8>, Ord<i16>, Ord<i64>,             // compares exactly with
                Ord<u8>, Ord<u16>, Ord<u32>, Ord<u64>,              // every other integer type
                Widen<i64>, Widen<f64>, Widen<fr64>,                // lossless, implicit
                Cast<i8>, Cast<i16>, Cast<u8>, Cast<u16>,           // checked, explicit
                Cast<u32>, Cast<u64>, Cast<f32>, Cast<fr32>,
                Hashable, Printable;

primitive u32 : Sum<self>, Sub<self>, Mul<self>, Div<self>, Mod<self>, Step,  // no Neg
                BitAnd<self>, BitOr<self>, BitXor<self>, BitNot, Shl<u32>, Shr<u32>,
                Ord<self>, ..., Widen<u64>, Widen<i64>, Widen<f64>, ...,
                Hashable, Printable;

primitive f64 : Sum<self>, Sub<self>, Mul<self>, Div<self>, Neg, Ord<self>,
                Cast<f32>, Cast<i32>, Cast<i64>, Cast<fr64>, ...,
                Hashable, Printable;

primitive bool : Not, Eq<self>, BitAnd<self>, BitOr<self>, BitXor<self>,
                 Hashable, Printable;

primitive char : Ord<self>, Step, Widen<u32>, Widen<i64>, Widen<u64>,
                 Hashable, Printable;

primitive fr32 : Sum<self>, Sub<self>, Mul<self>, Div<self>, Neg, Ord<self>,
                 Widen<fr64>, Sum<f32, f32>, Sub<f32, f32>, Mul<f32, f32>, Div<f32, f32>, ...;

primitive fr64 : Sum<self>, Sub<self>, Mul<self>, Div<self>, Neg, Ord<self>,
                 Sum<f64, f64>, Sub<f64, f64>, Mul<f64, f64>, Div<f64, f64>,   // fr64 op f64 -> f64
                 Cast<f64>, Cast<i32>, Cast<i64>, ...,
                 Hashable, Printable;
```

Mixed-type arithmetic comes from two places:

- **Widening.** `i32 + f64` and `fr64 + i32` work because `i32` widens losslessly to `f64` and `fr64` ([Widening during lookup](#widening-during-lookup)).
- **Explicit declarations**, for combinations that lose information. `fr64 + f64` cannot widen either way (`1/3` has no exact `f64`, and `0.1` has no exact `fr64`), so `fr64` declares `Sum<f64, f64>`, which returns an `f64`.

Together these give the [fractional type promotion rules](types.md#fraction-types) in the Type System chapter. Any other combination is a compile error that asks for an explicit cast.

Comparisons are the one place where every pair of integer types is declared. Comparing an `i32` holding `-1` with a `u32` holding `4000000000` is always mathematically exact, so comparing an `i32` with a `u32` (for example `i < array.length`) needs no cast.

Unsigned types have no `Neg`: `-x` on a `u32` is a compile error. `char` is a 32-bit Unicode scalar value. It is ordered by code point and steps with `++`, but has no arithmetic: write `(char) ((u32) c + 1)` to compute with code points. The cast back to `char` requires a valid scalar value.

### Arithmetic Semantics

Every numeric operation is total on the values its contract accepts, and its contract rejects the values for which there is no correct result:

| Operation | Contract |
|-----------|----------|
| Integer `+`, `-`, `*`, `++`, `--`, unary `-` | `requires:` the mathematical result fits the type. Overflow is a contract violation, never a silent wrap |
| Integer `/` and `%` | `requires: r != 0` (and not `MIN_VALUE / -1` for signed types). `/` truncates toward zero; `%` takes the sign of the left operand, so `(l / r) * r + l % r == l` |
| Fraction operations | `requires:` the reduced numerator and denominator fit the component type; `/` requires a non-zero divisor |
| Float operations | IEEE 754, no preconditions: overflow gives an infinity, `0.0 / 0.0` gives NaN |
| Float `==`, `<`, ... | `requires: !l.isNaN() && !r.isNaN()`. Comparing a NaN is a contract violation; test with `isNaN()` first |
| `<<`, `>>` | `requires:` the shift amount is below the bit width |
| `c[i]` on arrays and `str` | `requires: i < c.length` |

When wrapping behaviour is what you want (hashing, checksums, random number generators), call the named method instead of the operator. These are ordinary pure methods without overflow preconditions:

```blueprint
u32 h = hash.wrappingMul(31).wrappingAdd((u32) c);
i8 low = big.truncate<i8>();          // keep the low 8 bits
```

Contract checks are removed where the compiler can prove them (`for (u32 i = 0; i < a.length; i++) a[i]` never checks the index). They are also removed in builds compiled with `--contracts=off`. In such builds a violated precondition is **undefined behaviour**, built-in ones included: an out-of-range index reads arbitrary memory. See [Compilation Model](blueprints.md#compilation-model).

Because primitives are ordinary types, they:

- are checked against generic bounds like any class (`Stats.mean<i32>` checks `i32 : Sum<self>` against the declaration above);
- answer [type and value tests](#testing-for-operations) (`T implements Ord<self>`, `x instanceof i32`);
- are subtypes of `Object`. A primitive stored in an `Object` is boxed and keeps its type, so it can be tested and cast back.

### Arrays and strings

Arrays are built-in generic types, declared the same way. Arrays are **invariant**: a `Dog[]` is not an `Animal[]`, exactly like a generic class. Their operations are intrinsic, so arrays concatenate with `+` everywhere, without an import:

```blueprint
// std.core (conceptual)
primitive<T> T[] : Sum<self>,                   // a + b: new array of length a.length + b.length
                   Index<u32, T>,               // a[i]
                   IndexSet<u32, T>,            // a[i] = v
                   Eq<self>,                    // element-wise, using T's ==
                   Ord<self> when T : Ord<T>;   // lexicographic, only if the elements are ordered

i32[] a = {1, 2};
i32[] b = {3, 4, 5};
i32[] c = a + b;        // {1, 2, 3, 4, 5}
```

`Ord<self> when T : Ord<T>` is a **conditional implementation**: `i32[]` can be compared with `<` because `i32` can, while an array of a type without an order cannot. Class headers can use `when` the same way (`class Pair<A, B> : Ord<self> when A : Ord<A>, B : Ord<B>`).

Arrays are fixed-size, so `+` always allocates a new array and never modifies either operand.

`str` is its own primitive type, an immutable string (see [Strings](types.md#strings)). Its operations are declared in its header:

```blueprint
primitive str : Sum<self>,          // "Hello, " + name
                Sum<Printable>,     // "Total: " + 42, 42 + " items" (uses toString())
                Ord<self>,          // lexicographic order, value equality
                Index<u32, char>,   // s[i]; there is no IndexSet: strings are immutable
                Hashable, Printable;
```

`Sum<Printable>` is what makes `"Count: " + count` work for any `Printable` value. Lookup accepts subtypes ([step 1](#resolution-rules)), and `str + str` still uses the more specific `Sum<self>`.

Intrinsic operations cannot be replaced: a scoped instance that conflicts with them is a compile error (see [Coherence](#coherence-rules)). For element-wise vector math, use a dedicated type (for example `Vec2` above, or a `Vector<T>` class) instead of a bare array.

## Scoped Instances: `implement ... for`

A class lists its operations in its declaration (`class Vec2 : Sum<self>`). To give an operation to a type you **don't own**, such as a primitive, an array, or a class from another bundle, write an `implement` block:

```blueprint
// text/trim.bp
implement SubL<i32> for str {
    public static str subL(str l, i32 r) {
        return l.substring(0, l.length - (u32) r);
    }
}

export { SubL<i32> for str };
```

An `implement` block may only contain the methods its blueprints require. It cannot add fields or ordinary methods to the target type.

### When is an import needed?

The rule depends on **where the operation was declared**, not on where it is used:

| How the type got the operation | Part of the type? | Import needed to use the operator |
|--------------------------------|-------------------|-----------------------------------|
| In its own header: `class Money : Sum<self>` | Yes | No. Using `Money` is enough |
| Inherited: `blueprint Amount : Sum<self>`, `class Money : Amount` | Yes | No |
| Inherited from a superclass: `class Euro : Money` | Yes | No (resolves to `Money`'s instance) |
| Retrofitted: `implement Sum<self> for Money { ... }` | No | Yes: `import [Sum<self> for Money] from ...` |
| Built-in type (`i32`, `T[]`, ...): declared in its `primitive` header | Yes | No |

```blueprint
// money.bp
class Money : Sum<self> { ... }                  // intrinsic: comes with Money
implement Mul<i32> for Money { ... }             // retrofit: needs an import, even from the same file's users
export { Money, Mul<i32> for Money };

// shop.bp
import [Money] from bundle billing;
Money total = a + b;     // OK: Sum<self> is part of Money
Money triple = a * 3;    // COMPILE ERROR: Mul<i32> for Money is not imported

// report.bp
import [Money, Mul<i32> for Money] from bundle billing;
Money triple = a * 3;    // OK
```

A type's author who wants an operation to always be available puts it in the header. `implement` is for opt-in extras and for types you don't own.

### Importing instances

An instance from an `implement` block is **scoped**: it only applies in files that import it. Instance imports use the normal [module syntax](modules.md), naming the instance as `Blueprint for Type`:

```blueprint
import [SubL<i32> for str] from bundle text.trim;   // just this instance
import bundle text.trim;                             // everything the bundle exports, instances included

str s = "hello" - 3;   // str.subL("hello", 3) -> "he"
```

Without the import, `"hello" - 3` is a compile error. A library can therefore never change the meaning of `-` in code that did not ask for it.

Instances are exported with `export { SubL<i32> for str };` in the source file, like any other exported name. The bundle manifest does not list exports (see [Modules](modules.md#bundle-manifest)).

### Generic instances

`implement` blocks can be generic and bounded, like generic blueprints:

```blueprint
// A matrix supports + whenever its elements do
implement<T : Sum<self>> Sum<self> for Matrix<T> {
    public static self sumL(self l, self r) {
        Matrix<T> out = new Matrix<T>(l.rows, l.cols);
        for (u32 i = 0; i < l.cells.length; i++) {
            out.cells[i] = l.cells[i] + r.cells[i];   // uses T's Sum<self>
        }
        return out;
    }
}
```

### Coherence rules

For each operation, each pair of operand types must have **exactly one** visible implementation at every use site:

1. **Intrinsic instances** are declared in the type's own header (`class X : Sum<self>`, `primitive i32 : Sum<self>`, or inherited through `blueprint B : Sum<self>` / `class X : B`). They are part of the type and visible wherever the type is visible.
2. **Scoped instances** are declared with `implement ... for`, even in the same file or bundle as the type. They are visible only in the file that declares them and in files that import them.
3. Two visible instances for the same blueprint, type arguments and target type are a **compile error at the import**, even if the operator is never used.
4. A scoped instance can never shadow an intrinsic instance. Scoped instances only *add* operations; they never change existing ones.

```
Error: Conflicting instances of SubL<i32> for str
  From: text.trim       (import at app.bp:3)
  From: text.truncate   (import at app.bp:4)
  Suggestion: Import only one of the conflicting instances
```

> **Note**: Error messages shown in this documentation are not finalized, as the language implementation is not complete yet.

## Contracts on Operations

Operation blueprints are blueprints, so an operation can carry `requires`, `ensures` and `default` clauses. To attach a contract, refine the operation blueprint and implement the refinement:

```blueprint
blueprint TrimEnd : SubL<i32> {
    public static pure subL(l, r) {
        input:
            l: self,
            r: i32;
        output: self;
        requires: r >= 0 && r <= l.length;
        default: r == 0 ==> l;
        ensures: subL.length == l.length - r;
        ensures: forall i in 0..subL.length ==> subL[i] == l[i];
    }
}

implement TrimEnd for str {
    public static str subL(str l, i32 r) {
        return l.substring(0, l.length - (u32) r);
    }
}

str s = "hi" - 5;   // BluePrintException: Precondition violated: r <= l.length
```

`str` now implements `SubL<i32>` through `TrimEnd`, so `-` works, and every subtraction is checked like any other [blueprint contract](blueprints.md#compilation-model).

Contracts can also state **algebraic laws**, which make the operation's meaning explicit. A clause that only refers to the call's own parameters and result is checked at runtime like any other postcondition. A clause that quantifies over *all* values of a type (`forall x: T ==> ...`) cannot be checked at runtime. It is a **law**: never checked at runtime, used by the static verifier, and listed by `--debug-contracts` (see [Quantifiers](blueprints.md#quantifiers)):

```blueprint
blueprint AssociativeSum : Sum<self> {
    public static pure sumL(l, r) {
        input:
            l: self,
            r: self;
        output: self;
        ensures: forall x: self ==> sumL(sumL(l, r), x) == sumL(l, sumL(r, x));   // law
    }
}

blueprint CommutativeSum : Sum<self> {
    public static pure sumL(l, r) {
        input:
            l: self,
            r: self;
        output: self;
        ensures: sumL == sumL(r, l);                                             // checked
    }
}

class Money : CommutativeSum, AssociativeSum { ... }   // must satisfy both: still a Sum<self>
```

## Generic Programming with Operations

Operation blueprints can be used as [generic bounds](types.md#bounded-generics). This is the main benefit of the system: one generic method works for every type that supports the operations it needs, whether built in, written by you, or added through a scoped instance.

```blueprint
blueprint Aggregates {
    public static pure total<T : Sum<self>>(items, zero) {
        input:
            items: T[],
            zero: T;
        output: T;
        default: items.length == 0 ==> zero;
    }

    public static pure largest<T : Ord<self>>(items) {
        input: items: T[];
        output: T;
        requires: items.length > 0;
        ensures: forall x in items ==> largest >= x;
    }
}

class Agg : Aggregates {
    public static T total<T : Sum<self>>(T[] items, T zero) {
        T acc = zero;
        for (T item : items) {
            acc = acc + item;
        }
        return acc;
    }
}

i32 n      = Agg.total({1, 2, 3}, 0);                       // 6
Money sum  = Agg.total(invoices, new Money(0));             // Money
i32[] flat = Agg.total({{1, 2}, {3}, {4, 5}}, new i32[0]);  // {1, 2, 3, 4, 5}: arrays implement Sum<self>
```

Because `total` is pure, other contracts can use it directly:

```blueprint
blueprint Invoice {
    public pay(lines) {
        input: lines: Money[];
        output: void;
        requires: Agg.total(lines, new Money(0)) > new Money(0);   // total and > are both pure
    }
}
```

Inside a generic bound, `self` refers to the type parameter: `T : Sum<self>` means "`T` implements `Sum<T>`". Mixed bounds work too: `<T : MulL<f64>>` means "`T * f64` is valid and returns `T`". A bound is satisfied when the operation it describes resolves under the [resolution rules](#resolution-rules), including widening of the other operand: `f64` satisfies `DivL<i32>` because `i32 : Widen<f64>`. Several bounds are joined with `&`: `<T : Sum<self> & Ord<self>>`.

### Where instances are chosen

A bound is checked, and its instance chosen, **where the generic code is instantiated**: at the call site, with the instances visible there. The generic body itself never imports instances. If you import `SubL<i32> for str` and call a generic method that requires `T : SubL<i32>` with `T = str`, the call uses your instance. A caller without the import gets a bound-not-satisfied error.

This applies to the bounds of **generic methods** only. The type parameters of generic **classes and blueprints** (`class SortedList<T : Ord<self>>`) can only be satisfied by **intrinsic** instances. Otherwise a `SortedList<Point>` built in a file that imports one ordering of `Point` and used in a file that imports another would silently change its order. A scoped instance used for such a bound is a compile error:

```
Error: SortedList<Point> needs an intrinsic Ord<self> for Point
  Found only the scoped instance Ord<self> for Point (import at geo.bp:2)
  Suggestion: Declare Ord<self> in Point's header, or wrap Point in a class that does
```

## Conversions: `Cast<T>` and `Widen<T>`

Converting a value to another type is an operation like any other, described by two blueprints:

```blueprint
// Explicit conversion: (T) x
blueprint Cast<T> {
    public static pure cast(v) {
        input: v: self;
        output: T;
    }
}

// Lossless conversion: may also happen implicitly
blueprint Widen<T> : Cast<T> {
    public static pure cast(v) {
        input: v: self;
        output: T;
        ensures: (self) cast == v;    // converting back gives the original value
    }
}
```

`Widen<T>`'s contract makes "lossless" a checked property, not a promise: the round trip `(self) cast` must give back the original value, checked on every implicit conversion unless the compiler proves it (and a compile error if it proves a counterexample). That also means `T` must have a `Cast` back to `self`.

### When conversions happen

| Situation | Requires | Example |
|-----------|----------|---------|
| Explicit cast `(T) x` | `X : Cast<T>` (or `Widen<T>`) | `i8 small = (i8) count;` |
| Assignment, argument passing, `return` | `X : Widen<T>` | `i64 big = count;` |
| Operator lookup, when nothing else matches | `A : Widen<B>` or `B : Widen<A>` | `count + 0.5` |

Anything else is a compile error, which suggests the cast if one exists:

```
Error: Cannot implicitly convert i64 to i32
  i64 : Cast<i32> exists, but i64 : Widen<i32> does not (the conversion can lose information)
  Location: stats.bp:21:19
  Suggestion: Write (i32) total. Its contract requires total to be within the i32 range
```

> **Note**: Error messages shown in this documentation are not finalized, as the language implementation is not complete yet.

Subtyping is not a conversion. A `Dog` is already an `Animal`, so no `Cast` is involved. Downcasting `(Dog) animal` is a runtime type check whose failure is a contract violation (see [Type Casting](types.md#type-casting-and-checking)).

### Conversions between primitives

| From | Widens implicitly to | Explicit `Cast` only |
|------|----------------------|----------------------|
| `i8` | `i16`, `i32`, `i64`, `f32`, `f64`, `fr32`, `fr64` | all unsigned types |
| `i16` | `i32`, `i64`, `f32`, `f64`, `fr32`, `fr64` | `i8`, unsigned types |
| `i32` | `i64`, `f64`, `fr64` | smaller and unsigned integers, `f32`, `fr32` |
| `i64` | none | every other numeric type |
| `u8` | `u16`, `u32`, `u64`, `i16`, `i32`, `i64`, `f32`, `f64`, `fr32`, `fr64` | `i8` |
| `u16` | `u32`, `u64`, `i32`, `i64`, `f32`, `f64`, `fr64` | `i8`, `i16`, `u8`, `fr32` |
| `u32` | `u64`, `i64`, `f64` | smaller integers, `i32`, `f32`, fractions |
| `u64` | none | every other numeric type |
| `f32` | `f64` | integers, fractions |
| `f64` | none | `f32`, integers, fractions |
| `fr32` | `fr64` | integers, floats |
| `fr64` | none | integers, floats, `fr32` |

What a `Cast` does is stated in its contract, so it is never a surprise:

| Kind of cast | Contract |
|--------------|----------|
| Integer to a narrower or differently signed integer | `requires:` the value fits the target range. Out of range is a contract violation (a compile error for constants) |
| Float or fraction to integer | Truncates toward zero; `requires:` the value is finite and the result fits |
| `f64` to `f32`, fraction to float | Rounds to the nearest representable value |
| Integer or float to a fraction | `requires:` numerator and denominator fit the component type |

Wrapping bit-level truncation is a separately named method, never a cast: `i8 low = big.truncate<i8>();`.

### Numeric literals

Literals have no fixed type, and there are no literal suffixes. An expression made only of literals and operators (a **constant expression**, such as `1/2`, `60 * 60 * 24` or `-3/4`) is evaluated **exactly**, as a rational number, at compile time. The result is then converted to the type the context expects:

| Expected type | Rule | Examples |
|---------------|------|----------|
| Integer type | The value must be an integer that fits | `u8 e = 250;` OK; `u8 e = 300;` and `i32 x = 7/2;` are errors |
| Fraction type | Numerator and denominator must fit the components | `fr64 h = 1/2;` is exactly ½ |
| Float type | Rounded to the nearest value | `f32 x = 1.5;`, `f64 t = 1/3;` |
| None (`var`, `Object`, generic `T`, overload choice) | Integer value: `i32`, or `i64`, then `u64` if it does not fit. Non-integer value from `/`: `fr64`. Any decimal literal (`1.5`): `f64` | `var n = 7;` is `i32`, `var q = 1/3;` is `fr64` |

So `{1/2, 1/3}` is an `fr64[]`, and `Object[] cells = {42, 1/2}` holds an `i32` and an `fr64`. Integer division of **variables** is ordinary integer division: with `i32 a = 7`, `a / 2` is `3`. A constant expression that divides by zero is a compile error.

Characters are literals of type `char` (`'a'`, `'\n'`, `'\u{1F600}'`). String literals are `str`.

### Conversions on your own types

Classes declare conversions like any other operation:

```blueprint
class Point2 : Widen<Point3> {              // (x, y) -> (x, y, 0): nothing is lost
    public static Point3 cast(self v) { return new Point3(v.x, v.y, 0.0); }
}

class Point3 : Cast<Point2> {               // drops z: explicit only
    public static Point2 cast(self v) { return new Point2(v.x, v.y); }
}

Point3 p = new Point2(1.0, 2.0);            // implicit: Widen
Point2 q = (Point2) p;                      // explicit: Cast
```

`Point2 : Widen<Point3>` is accepted because the round trip `(Point2)(Point3) v == v` holds, as `Widen`'s contract requires. A type can declare several conversions. Its `cast` methods differ only in their return type, which is allowed for `cast` and for no other method. Each one is selected by the target type of the conversion, so `cast` methods are never called by name: write `(Point2) p`, not `Point3.cast(p)`.

## Testing for Operations

Every type declares its operations, primitives included, so code can ask whether a type has one. There are two tests. They differ because operations dispatch on **static** types (see [Inheritance and static dispatch](#inheritance-and-static-dispatch)):

| Test | Asks about | Decided | Makes operators usable? |
|------|------------|---------|-------------------------|
| `T implements B` | A **type** | At compile time, for each instantiation | Yes: narrows `T` in the true branch |
| `x instanceof B` | The **runtime class** of a value | At runtime | No: only tells you what to cast to |

### Type tests: `T implements B`

`implements` takes a type and a blueprint. In generic code the type is known for each instantiation, so the test is decided at compile time and the untaken branch is removed. Inside the true branch the compiler treats the test as a bound, so the operator resolves:

```blueprint
public static T combine<T>(T l, T r) {
    if (T implements Sum<self>) {
        return l + r;              // T : Sum<self> holds here
    }
    if (T implements Ord<self>) {
        return l >= r ? l : r;     // T : Ord<self> holds here
    }
    return l;                      // neither: keep the left value
}

combine(2, 3);           // T = i32: compiled to `return l + r;`, result 5
combine("ab", "c");      // T = str: str implements Sum<self>, result "abc"
combine(true, false);    // T = bool: neither applies, compiled to `return l;`
```

The test counts intrinsic instances and scoped instances visible at the instantiation site, the same set a [bound](#where-instances-are-chosen) would use.

### Tests in contracts

Because `implements` is a boolean expression, it can be used in `requires`, `ensures`, `default` and `invariant` clauses. That gives three levels of strictness for the same requirement:

```blueprint
blueprint Folding {
    // 1. Bound: callers with an unsupported T don't compile. Prefer this.
    public sum<T : Sum<self>>(items, zero) {
        input:
            items: T[],
            zero: T;
        output: T;
    }

    // 2. Contract: the requirement can be combined with value conditions.
    public fold<T>(items, combine) {
        input:
            items: T[],
            combine: pure Function<T, T, T>?;
        output: T;
        requires: items.length > 0;
        requires: (T implements Sum<self>) || combine != null;
    }
}

// 3. Body test: optional behaviour, as in combine() above.
```

A `requires` clause made of type tests only is always decided at compile time, so a violating call is a compile error (the violation is proven). When it is mixed with value conditions (`|| combine != null`), the type part is constant-folded per instantiation and the rest is checked at runtime as usual.

### Value tests: `x instanceof B`

`instanceof` asks about the runtime class of a value. It works on every value, including boxed primitives:

```blueprint
Object[] cells = {42, "total", 1/2, new Money(500)};

for (Object c : cells) {
    if (c instanceof i32) {
        i32 n = (i32) c;
        DefaultLogger.log(n + 1);        // OK: n is statically an i32 (log takes any Printable)
    }
    if (c instanceof Sum<self>) {
        // true for 42, "total", 1/2 and Money; self is the runtime class of c
        // c + c;                         // COMPILE ERROR: c is still statically Object
    }
}
```

A value test **cannot** enable an operator. `c + c` is resolved at compile time on `c`'s static type (`Object`), and no runtime check can change that. Cast to a concrete type, or use a type test on a type parameter, to get a type-level guarantee.

The same applies inside generic code. In `combine<T>(T l, T r)`, `l instanceof Sum<self>` could be true for a subclass value even when `T` itself has no `+`, and `l + r` dispatches on `T`. To guard an operator, test `T implements ...`, not `l instanceof ...`.

## Calling Operations as Functions

An operation method is an ordinary static method, so it can be called by name and passed as a function value (`cast` is the exception, see [Conversions on your own types](#conversions-on-your-own-types)):

```blueprint
Vec2 c = Vec2.sumL(a, b);                       // same as a + b
str  t = str.subL("hello", 3);                  // requires the scoped instance to be visible

Function<Vec2, Vec2, Vec2> add = Vec2.sumL;     // operation as a first-class function
Vec2 total = vectors.reduce(Vec2.zero(), add);
```

The operator form is preferred in normal code. The named form is useful for higher-order functions and for being explicit about which side's implementation runs.

## Compilation Model

1. **Parsing**: Operators are parsed with fixed precedence and associativity (see the [precedence table](syntax.md#operator-precedence)). Precedence does **not** depend on the operand types.
2. **Resolution**: Each operator expression is rewritten to a static method call using the [resolution rules](#resolution-rules) and the instances visible in the file.
3. **Contract injection**: If the chosen implementation comes from a blueprint with contracts, its checks are injected as for any other method.
4. **Lowering**: Operations of primitive types become single LLVM instructions. Other instances become direct calls with no virtual dispatch, which LLVM can inline.

> **Note**: Performance characteristics are conceptual, as the language implementation is not complete yet.
