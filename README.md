# BluePrint Programming Language

BluePrint is a modern programming language that combines the structure of object-oriented programming, the elegance of functional programming, and the verifiability of design by contract. It is designed to be simple, efficient, and expressive. It features a clean syntax, strong static typing, and a powerful standard library. The language's key feature is the blueprint system, which allows developers to define all preconditions, postconditions, and invariants for classes and methods, ensuring robust and reliable code without the fluff of each method having a separate base case, error catching, etc.

## Why BluePrint

BluePrint was created to enable writing clean, expressive code without repetitive boilerplate or tedious parameter checks. Inspired by the Java Modeling Language (JML), BluePrint aims to make intent and correctness explicit, letting developers focus on core logic rather than defensive programming.

## Project Structure

```
bluePrint/
├── docs/                  # Documentation
├── stdlib/                # Standard library bundles
│   ├── core/              # Core system blueprints
│   ├── collections/       # Collection framework
│   ├── io/                # I/O operations
│   ├── text/              # String processing
│   ├── math/              # Mathematical operations
│   ├── concurrent/        # Threading and concurrency
│   ├── network/           # Network operations
│   └── time/              # Date and time utilities
└── README.md              # This file
```

## Documentation

The language documentation is written in Markdown and can be generated into a single HTML file.

1. Navigate to the `docs` directory.
2. Install the required dependencies using `npm install`.
3. Run the build script with `npm run build` to generate the HTML documentation.
4. The generated documentation will be available in `docs/build/index.html`.

or alternatively, you can serve the documentation locally using `npm run serve`, which will host it at `http://localhost:3000`.

### Documentation Files

- `docs/docs/blueprints.md` - Blueprint system overview
- `docs/docs/concurrency.md` - Concurrency model
- `docs/docs/control-flow.md` - Control flow constructs
- `docs/docs/examples.md` - Code examples
- `docs/docs/exceptions.md` - Exception handling and error management
- `docs/docs/functions.md` - Functions
- `docs/docs/index.md` - Introduction and getting started
- `docs/docs/memory.md` - Memory management: reference counting, destructors, and RAII
- `docs/docs/modules.md` - Module system
- `docs/docs/operators.md` - Operation blueprints (operator typeclasses), conversions, and scoped instances
- `docs/docs/stdlib.md` - Standard library
- `docs/docs/syntax.md` - Language syntax
- `docs/docs/types.md` - Type system

The design decisions behind the docs, and the reasoning for each, are recorded in [DesignReview.md](DesignReview.md).

## Compiler Development

The compiler is implemented in C++ and targets LLVM IR. It is built with CMake:

```
cmake -S . -B build
cmake --build build
```

The test programs in `test/` track the features of each [roadmap](Roadmap.md) version.

## License

This project is licensed under the MIT License - see the [LICENSE](LICENSE) file for details.
