# BluePrint Programming Language

Welcome to the BluePrint programming language documentation. BluePrint is a strongly-typed, object-oriented programming language with built-in behavioral specifications called **blueprints**.

## Overview

BluePrint brings together three traditions:

- the **structure of object-oriented programming**: classes, inheritance, encapsulation and polymorphism;
- the **elegance of functional programming**: function-style operation typeclasses, lambdas, and generic code written against capabilities rather than class hierarchies;
- the **verifiability of design by contract**: preconditions, postconditions and invariants. A violation the compiler can prove is a compile error; everything else is checked at runtime.

**Blueprints** tie the three together. The same construct describes a class's interface, an operation such as `+`, and the contract both must keep. It is the language's defining feature: a behavioral specification of what code expects, what it guarantees, and how it behaves.

### Key Features

- **Built-in Blueprints**: First-class behavioral specifications
- **Strong Type System**: Compile-time type safety with inference. Everything is typed, primitives included: `i32` is declared like a class and can be tested with `implements` and `instanceof`
- **Object-Oriented**: Classes, inheritance, and polymorphism
- **Operation Blueprints**: Every operator (`+`, `==`, `[]`, ...) is defined by function-style typeclasses such as `Sum<T>`, so any type, built-ins included, can opt in to an operator and be used in generic code that needs it
- **Concurrency Support**: Async/await on a work-stealing task pool, OS threads, channels, and `synchronized` contracts
- **C-style Syntax**: Familiar syntax for developers coming from C, Java, or similar languages

### Design Goals

- **Unification**: OOP structure, functional elegance and contract verifiability in one coherent system, built on a single construct (the blueprint)
- **Reliability**: Specifications catch errors at compile-time and runtime
- **Clarity**: Code is self-documenting through blueprints
- **Performance**: Compile to efficient native code via LLVM
- **Safety**: Strong typing and contracts prevent common bugs
- **Memory Safety**: Automatic reference counting with RAII-style destructors, no null dereferences thanks to non-null types, and bounds, overflow and cast checks as contracts. These guarantees hold in builds with contracts on (the default); `--contracts=off` trades them for speed (see [Memory Management](memory.md))
- **Developer Experience**: Prioritizes ease of development and code readability over raw execution speed

> **Note on Performance**: Performance characteristics will be determined after the language implementation is complete. BluePrint prioritizes development ease and code readability over maximum execution speed, though it aims for reasonable performance through LLVM compilation.

## Getting Started

### Installation

BluePrint is in early development (the latest complete version is v0.1.0, the extended type system) and has no installer yet. To build the compiler from source, see the `README.md` in the repository.

### Hello, World!

```blueprint
class HelloWorld : Application {
    public static void main(str[] args) {
        DefaultLogger.log("Hello, World!");
    }
}
```

### Your First Blueprint

```blueprint
blueprint Calculator {
    public max(a, b) {
        input:
            a: i32,
            b: i32;
        output: i32;
        ensures: max >= a && max >= b;
        ensures: max == a || max == b;
    }
    
    public static sqrt(x) {
        input: x: f64;
        output: f64;
        requires: x >= 0.0;
        ensures: sqrt * sqrt >= x - 0.001 && sqrt * sqrt <= x + 0.001;
    }
}

class BasicCalculator : Calculator {
    public i32 max(i32 a, i32 b) {
        return a > b ? a : b;
    }
    
    public static f64 sqrt(f64 x) {
        return Math.sqrt(x);   // Math is the std.math class
    }
}
```

### Basic Syntax Overview

BluePrint separates interface specifications (blueprints) from implementations (classes). Blueprints define behavioral contracts using `requires` (preconditions), `default` (declarative base cases) and `ensures` (postconditions), while classes provide the actual implementation. The compiler reports violations it can prove as compile errors, removes checks it can prove always hold, and checks the rest at runtime.

A few rules shape everyday code:

- **References are non-null** unless their type is written `T?`.
- **Operators are operations**: `a + b` calls a static method of an operation blueprint such as `Sum<T>`, for built-in and user types alike.
- **Only lossless conversions are implicit**. Everything else is an explicit cast, whose contract says what it does.
- **Every type has `==`**: reference equality from `Object`, unless the type defines value equality.
- **Bugs are contract violations**: integer overflow, an index out of range or a failed cast throw `BluePrintException`, like a broken precondition. Exceptions are for failures the caller can't prevent, such as a missing file.

## Documentation Structure

This documentation is organized in the following order:

1. **[Introduction](index.md)** - Overview, goals, and getting started
2. **[Syntax](syntax.md)** - Basic language syntax, keywords, and operators
3. **[Type System](types.md)** - Primitive types, strings, null safety, generics, and inheritance
4. **[Control Flow](control-flow.md)** - Conditionals, loops, and pattern matching
5. **[Functions](functions.md)** - Method declarations, overloading, and async methods
6. **[Blueprint Specifications](blueprints.md)** - Core feature: contracts and verification
7. **[Operations](operators.md)** - Operator typeclasses (`Sum<T>`, `Ord<T>`, ...), conversions, `self`, and scoped instances
8. **[Memory Management](memory.md)** - Reference counting, destructors, and RAII
9. **[Concurrency](concurrency.md)** - Async/await, threading, and synchronization
10. **[Exception Handling](exceptions.md)** - Error handling and contract violations
11. **[Modules](modules.md)** - Import system, bundles, and code organization
12. **[Standard Library](stdlib.md)** - Built-in functionality and system blueprints
13. **[Examples](examples.md)** - Practical applications and code samples

Each section builds upon previous concepts, so it's recommended to read them in order when learning the language.

> **Quick Start**: For hands-on examples, see the [Comprehensive Web Service Example](examples.md#comprehensive-web-service-example) which demonstrates most language features in a practical application.
