<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/logo-dark.svg">
  <img src="docs/logo.svg" alt="BluePrint logo" width="180">
</picture>

<h1>BluePrint</h1>

<p><strong>Object-oriented structure, functional elegance and design by contract, in one language.</strong></p>

<p>
  <img alt="Status: early development" src="https://img.shields.io/badge/status-early_development-9B4500?style=flat-square">
  <a href="Roadmap.md"><img alt="Roadmap: v0.1.0 complete" src="https://img.shields.io/badge/roadmap-v0.1.0_complete-005C55?style=flat-square"></a>
  <img alt="Compiler: C++17" src="https://img.shields.io/badge/compiler-C%2B%2B17-005C55?style=flat-square&logo=cplusplus&logoColor=white">
  <img alt="Backend: LLVM" src="https://img.shields.io/badge/backend-LLVM-005C55?style=flat-square&logo=llvm&logoColor=white">
  <a href="https://blueprint.twankuipers.nl"><img alt="Docs: 13 chapters" src="https://img.shields.io/badge/docs-13_chapters-0F766E?style=flat-square"></a>
  <a href="LICENSE"><img alt="License: Apache 2.0" src="https://img.shields.io/badge/license-Apache_2.0-0F766E?style=flat-square"></a>
</p>

<p>
  <a href="https://blueprint.twankuipers.nl"><strong>Documentation</strong></a>
  &nbsp;·&nbsp;
  <a href="https://blueprint.twankuipers.nl/#blueprints"><strong>Blueprints</strong></a>
  &nbsp;·&nbsp;
  <a href="https://blueprint.twankuipers.nl/#examples"><strong>Examples</strong></a>
  &nbsp;·&nbsp;
  <a href="Roadmap.md"><strong>Roadmap</strong></a>
</p>

</div>

---

BluePrint is a modern programming language that combines the structure of object-oriented programming, the elegance of functional programming, and the verifiability of design by contract. It is designed to be simple, efficient, and expressive. It features a clean syntax, strong static typing, and a powerful standard library. The language's key feature is the blueprint system, which allows developers to define all preconditions, postconditions, and invariants for classes and methods, ensuring robust and reliable code without the fluff of each method having a separate base case, error catching, etc.

## A first look

A **blueprint** states what a method expects and what it guarantees. A class implements it, and the compiler checks the contract: violations it can prove are compile errors, the rest is checked at runtime.

```java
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

<sub>From <a href="docs/docs/index.md#your-first-blueprint">Your First Blueprint</a>. GitHub has no BluePrint highlighter, so the example is highlighted as Java.</sub>

## Why BluePrint

BluePrint was created to enable writing clean, expressive code without repetitive boilerplate or tedious parameter checks. Inspired by the Java Modeling Language (JML), BluePrint aims to make intent and correctness explicit, letting developers focus on core logic rather than defensive programming.

<table>
  <tr>
    <th width="33%" align="left">Object-oriented structure</th>
    <th width="33%" align="left">Functional elegance</th>
    <th width="33%" align="left">Design by contract</th>
  </tr>
  <tr valign="top">
    <td>Classes, inheritance, encapsulation and polymorphism.</td>
    <td>Function-style operation typeclasses, lambdas, and generic code written against capabilities rather than class hierarchies.</td>
    <td>Preconditions, postconditions and invariants. A violation the compiler can prove is a compile error; everything else is checked at runtime.</td>
  </tr>
</table>

**Blueprints** tie the three together. The same construct describes a class's interface, an operation such as `+`, and the contract both must keep.

### Key features

- **Built-in blueprints:** first-class behavioral specifications with `requires`, `ensures` and `default`.
- **Strong type system:** everything is typed, primitives included. `i32` is declared like a class and can be tested with `implements` and `instanceof`.
- **Operation blueprints:** every operator (`+`, `==`, `[]`, ...) is defined by a typeclass such as `Sum<T>`, so any type, built-ins included, can opt in to an operator.
- **Null safety:** references are non-null unless their type is written `T?`.
- **Memory safety:** automatic reference counting with RAII-style destructors, and bounds, overflow and cast checks as contracts.
- **Concurrency:** async/await on a work-stealing task pool, OS threads, channels, and `synchronized` contracts.
- **C-style syntax:** familiar to developers coming from C, Java, or similar languages.

## Documentation

The documentation is published at **[blueprint.twankuipers.nl](https://blueprint.twankuipers.nl)**, a searchable site with light and dark themes. Its 13 chapters are written in Markdown in [`docs/docs/`](docs/docs/), which also read well on GitHub.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset=".github/assets/docs-dark.png">
  <img src=".github/assets/docs-light.png" alt="The BluePrint documentation site, showing the Blueprint specifications chapter">
</picture>

| # | Chapter | Covers |
|---|---------|--------|
| 01 | [Introduction](https://blueprint.twankuipers.nl/#index) | Overview, goals, and getting started |
| 02 | [Syntax](https://blueprint.twankuipers.nl/#syntax) | Basic language syntax, keywords, and operators |
| 03 | [Type system](https://blueprint.twankuipers.nl/#types) | Primitive types, strings, null safety, generics, and inheritance |
| 04 | [Control flow](https://blueprint.twankuipers.nl/#control-flow) | Conditionals, loops, and pattern matching |
| 05 | [Functions](https://blueprint.twankuipers.nl/#functions) | Method declarations, overloading, and async methods |
| 06 | [Blueprint specifications](https://blueprint.twankuipers.nl/#blueprints) | Core feature: contracts and verification |
| 07 | [Operations](https://blueprint.twankuipers.nl/#operators) | Operation blueprints (operator typeclasses), conversions, and scoped instances |
| 08 | [Memory management](https://blueprint.twankuipers.nl/#memory) | Reference counting, destructors, and RAII |
| 09 | [Concurrency](https://blueprint.twankuipers.nl/#concurrency) | Async/await, threading, and synchronization |
| 10 | [Exception handling](https://blueprint.twankuipers.nl/#exceptions) | Error handling and contract violations |
| 11 | [Modules](https://blueprint.twankuipers.nl/#modules) | Import system, bundles, and code organization |
| 12 | [Standard library](https://blueprint.twankuipers.nl/#stdlib) | Built-in functionality and system blueprints |
| 13 | [Examples](https://blueprint.twankuipers.nl/#examples) | Practical applications and code samples |

### Building the documentation site

Requires [Node.js](https://nodejs.org/).

```sh
cd docs
npm install
npm run build    # writes the site to docs/build/
npm run serve    # serves it at http://localhost:3000
```

You can also open `docs/build/index.html` directly in a browser. Every push to `master` that changes `docs/` rebuilds the site and deploys it to [blueprint.twankuipers.nl](https://blueprint.twankuipers.nl) through GitHub Pages. The site's house style is described in [DESIGN.md](DESIGN.md).

## Status

BluePrint is in early development. The compiler is built version by version, and each version builds only on features from earlier ones. The latest complete version is **v0.1.0**, the extended type system; v0.2.0, the object-oriented core, is next. See the [roadmap](Roadmap.md) for every item.

| Phase | Versions | Focus | Status |
|-------|----------|-------|--------|
| 1. Foundation & type system | v0.0 – v0.4 | Primitives, control flow, classes, memory, generics | v0.0 and v0.1 complete, v0.2 next |
| 2. The BluePrint layer | v1.0 – v1.6 | Blueprints, modules, contracts, operation blueprints, core library | Planned |
| 3. Functional, collections & async | v2.0 – v2.3 | Functional constructs, collections, error handling, concurrency | Planned |
| 4. Ecosystem | v3.0 – v3.1 | Remaining standard library (I/O, text, math, time), compilation polish | Planned |
| 5. Self-hosting | v4.0 – v4.1 | Native interop, LLVM library, BluePrint compiler written in BluePrint | Planned |

## Building the compiler

The compiler is implemented in C++17 and targets LLVM IR. You need CMake and an LLVM installation that CMake can find.

```sh
cmake -S . -B build
cmake --build build
```

This produces `build/BluePrint`:

```text
Usage: BluePrint [options] <source_file>
Options:
  --help, -h             Show this help message and exit
  --verbose, -v          Enable verbose output during lexing/parsing
  --emit-obj <path>      Emit AOT object file (default: <source>.o)
  --emit-ir <path>       Emit LLVM IR (.ll) file
  --emit-exe <path>      Link object file into native executable
```

The test programs in [`test/`](test/) track the features of each [roadmap](Roadmap.md) version. Programs that must abort at runtime (overflow, division by zero, ...) live in [`test/aborts/`](test/aborts/); `test/run-abort-tests.sh build/BluePrint` checks each one fails with its expected message.

<details>
<summary><strong>Project structure</strong></summary>

```
blueprint/
├── src/                   # Compiler (C++, LLVM)
│   ├── lexer/             # Tokens and lexer
│   ├── parser/            # Parser
│   ├── ast/               # Abstract syntax tree
│   └── codegen/           # LLVM IR generation
├── test/                  # Test programs, one per roadmap version
├── stdlib/                # Standard library bundles
│   ├── core/              # Core system blueprints
│   ├── collections/       # Collection framework
│   ├── io/                # I/O operations
│   ├── text/              # String processing
│   ├── math/              # Mathematical operations
│   ├── concurrent/        # Threading and concurrency
│   ├── network/           # Network operations
│   └── time/              # Date and time utilities
├── docs/                  # Documentation
│   ├── docs/              # The chapters (Markdown)
│   ├── src/               # Documentation site styles and script
│   └── build.js           # Documentation site generator
├── CMakeLists.txt         # Compiler build
├── Roadmap.md             # Version-by-version plan
├── DESIGN.md              # Documentation house style
└── README.md              # This file
```

</details>

## License

This project is licensed under the Apache License 2.0. See the [LICENSE](LICENSE) file for details.
