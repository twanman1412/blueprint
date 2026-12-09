### Core Files
- `commonAST.hpp` - Types: primitive, array and class types, and typed identifiers (parameters)
- `programAST.hpp` - The base of top-level declarations

### Language Construct Files
- `classAST.hpp` - Classes: fields, methods and constructors, the superclass and modifiers
- `exprAST.hpp` - Expressions (values), including `this`, `super.method(...)` and `new`
- `stmtAST.hpp` - Statements (actions and control flow), including `super(...)`

Blueprints, enums and imports get their files when the [roadmap](../../Roadmap.md) reaches them.
