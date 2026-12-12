### Core Files
- `commonAST.hpp` / `commonAST.cpp` - Types: primitive, array, class and nullable (`T?`) types, and typed identifiers (parameters)
- `programAST.hpp` - The base of top-level declarations

### Language Construct Files
- `classAST.hpp` - Classes: fields, methods, constructors and the destructor, the superclass and modifiers
- `exprAST.hpp` - Expressions (values), including `this`, `super.method(...)`, `new`, `null`, `?.`, `??`, casts, `as` and `instanceof`
- `stmtAST.hpp` - Statements (actions and control flow), including `super(...)` and calls through `?.`

Blueprints, enums and imports get their files when the [roadmap](../../Roadmap.md) reaches them.
