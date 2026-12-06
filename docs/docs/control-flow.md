# Control Flow

BluePrint provides several control flow constructs.

## Conditional Statements

### if-else

```blueprint
if (condition) {
    // code block
} else if (anotherCondition) {
    // code block
} else {
    // code block
}
```

## Loops

### while loops

```blueprint
while (condition) {
    // loop body
}
```

### do-while loops

```blueprint
do {
    // loop body (executes at least once)
} while (condition);
```

### for loops

```blueprint
for (u32 i = 0; i < 10; i++) {
    // loop body
}

// Enhanced for loop: works on anything Iterable (arrays, str, collections, ranges)
for (i32 item : array) {
    // iterate over array
}

// Range-based for loop
for (i32 i : 0..10) {
    // iterate from 0 to 9
}

// Inclusive range-based for loop
for (i32 i : 0..=10) {
    // iterate from 0 to 10
}
```

A range is a `Range<T>` value, iterable for any `T : Step & Ord<self>`. See [Ranges and Iteration](types.md#ranges-and-iteration).

## Switch Statements

```blueprint
switch (value) {
    case 1:
        // code
        break;
    case 2:
    case 3:
        // code for both 2 and 3
        break;
    default:
        // default case
        break;
}
```

`switch` works on integer, `char` and `str` values. Each `case` label must be a constant, and two equal labels are a compile error. Like C, execution falls through to the next case unless it hits `break`. Use `switch` for this C-style control flow, and `match` for everything else.

## Pattern Matching

`match` selects a branch by the **runtime type** or **value** of an expression. Each `case` is either a type pattern (`case Type name ->`), which binds the value as that type, or a constant pattern (`case 1, 2 ->`). Cases are tried top to bottom, only the first matching branch runs (there is no fall-through), and a `default ->` branch is required unless the subject is a `bool` with both `true` and `false` covered:

```blueprint
// Result type for error handling
abstract class Result<T, E> {   // abstract: only the subclasses are instantiated
    public static Result<T, E> ok(T value) {
        return new OkResult<T, E>(value);
    }

    public static Result<T, E> error(E error) {
        return new ErrorResult<T, E>(error);
    }
}

class OkResult<T, E> : Result<T, E> {
    public T value;
    public OkResult(T value) { this.value = value; }
}

class ErrorResult<T, E> : Result<T, E> {
    public E error;
    public ErrorResult(E error) { this.error = error; }
}

class FileProcessor {
    public void handleFileResult(Result<str, IOException> result) {
        match (result) {
            case OkResult<str, IOException> ok -> {
                DefaultLogger.log("File content: " + ok.value);
            }
            case ErrorResult<str, IOException> err -> {
                DefaultLogger.error("File error: " + err.error.getMessage());
            }
            default -> {
                DefaultLogger.warn("Unknown result kind");
            }
        }
    }

    public str describe(i32 code) {
        match (code) {
            case 200 -> { return "OK"; }
            case 301, 302 -> { return "Redirect"; }
            case 404 -> { return "Not Found"; }
            default -> { return "Status " + code; }
        }
    }
}
```

A type pattern is equivalent to an `instanceof` test followed by a cast, so `match` never needs separate casts.

## Error Handling

### Try-Catch Blocks

```blueprint
class FileProcessor {
    public void processFile(str filename) {
        try {
            str content = Files.readAllText(filename);
            // Process content
        } catch (FileNotFoundException e) {
            DefaultLogger.error("File not found: " + filename);
        } catch (IOException e) {
            DefaultLogger.error("IO Error: " + e.getMessage());
        } finally {
            // Cleanup code
        }
    }
}
```

### Try-With-Resources

```blueprint
try (FileReader reader = new FileReader("data.txt")) {
    str line = reader.readLine();
}   // reader.close() runs here, also when an exception leaves the block
```

The resource's type must implement `AutoCloseable` (from `std.core`). Resources are closed in reverse order of declaration. See [Exception Handling](exceptions.md#try-with-resources).

### Blueprint Contracts in Control Flow

Blueprints can specify behavior within loops and conditionals:

```blueprint
blueprint LoopProcessor {
    public processItems(items) {
        input: items: i32[];
        output: i32[];
        ensures: processItems.length == items.length;
        ensures: forall i in 0..items.length ==> processItems[i] > items[i];
    }
}

class ArrayProcessor : LoopProcessor {
    public i32[] processItems(i32[] items) {
        i32[] result = new i32[items.length];
        
        for (u32 i = 0; i < items.length; i++) {
            result[i] = items[i] + 1;  // Ensures postcondition
        }
        
        return result;
    }
}
```
