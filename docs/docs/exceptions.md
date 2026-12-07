# Exception Handling

BluePrint separates two kinds of failure:

- **Contract violations** are bugs: a caller broke a precondition, or an implementation broke a postcondition or invariant. They throw `BluePrintException`, and the compiler reports them at compile time whenever it can prove them. This includes the built-in contracts of the standard library: integer overflow, an index out of range, a failed cast.
- **Exceptions** are expected failures that depend on the outside world: a missing file, a lost connection, malformed input. A blueprint lists them in its `throws` clause.

## Requires or Throws?

Because `requires` is checked before anything else runs, an exception can never cover the same case as a precondition. Pick one per case:

| Use | When | Example |
|-----|------|---------|
| `requires` | The caller can know beforehand whether the call is valid | `requires: b != 0;`, `requires: index < length;` |
| `throws` | Success depends on things the caller cannot check in advance | `throws: FileNotFoundException;` |

```blueprint
blueprint SafeMath {
    // Dividing by zero is a caller bug: a precondition
    public divide(a, b) {
        input: a: f64, b: f64;
        output: f64;
        requires: b != 0.0;
    }
}

blueprint ConfigLoader {
    // Whether the file exists can change at any moment: an exception
    public load(path) {
        input: path: str;
        output: Config;
        throws: FileNotFoundException, ParseException;
    }
}
```

Writing both for the same case (`requires: b != 0.0;` together with an exceptional postcondition that only applies when `b == 0.0`) is pointless: the exception can never be thrown for that case, because the precondition is checked first.

A precondition that could become false between the caller's check and the call, for example because another thread can change the state, belongs in `throws`. `requires: !channel.isClosed()` is racy; `throws: ChannelClosedException` is not.

## Standard Exception Hierarchy

```
Exception (base type)
├── IOException
│   ├── FileNotFoundException
│   ├── NetworkException
│   └── TimeoutException
├── ParseException
├── SecurityException
├── InterruptedException
├── ChannelClosedException
└── BluePrintException             (contract violations; never listed in throws)
```

Your own exceptions extend `Exception` or one of its subclasses.

Many errors that are exceptions in other languages are **contract violations** in BluePrint, because the built-in operations carry contracts:

| Situation | Why it is a contract violation |
|-----------|--------------------------------|
| Array or string index out of range | `Index<u32, T>` requires `i < length` |
| Integer overflow, fraction overflow | The arithmetic operations require the result to fit (see [Arithmetic Semantics](operators.md#arithmetic-semantics)) |
| Integer or fraction division by zero | Integer and fraction `Div` require `r != 0` |
| Out-of-range narrowing cast `(i8) 1000` | The `Cast` requires the value to fit |
| Failed downcast `(Dog) animal`, cast of `null` to `T` | The cast requires the value to have the target type |
| Comparing a floating-point NaN | `Eq`/`Ord` on floats require non-NaN operands |
| Calling a method on an explicitly destroyed object | Methods require the object not to be destroyed (see [Explicit Destruction](memory.md#2-explicit-destruction)) |
| Dereferencing `null` | Impossible: only `T?` can be null, and it must be checked first |

Running out of memory and stack overflow are fatal errors. They terminate the program and cannot be caught.

### Checked Exceptions and Blueprints

Exceptions are checked at **blueprint boundaries**:

- A method that implements a blueprint method may only let the exceptions listed in that blueprint's `throws` clause escape (subclasses included). If several blueprints specify the method, only exceptions that **all** of them list may escape. The compiler rejects an implementation that can let any other exception escape.
- Methods without a blueprint have no `throws` clause and are not checked. Instead the compiler **infers** the set of exceptions each one can throw, from the `throw` statements and the calls in its body. That inferred set is what the check above sees when a blueprint method calls a blueprintless helper.
- `BluePrintException` is always possible and never listed.

```blueprint
class Loader : ConfigLoader {                 // load() may throw FileNotFoundException, ParseException
    public Config load(str path) {
        str text = readAll(path);             // readAll can throw FileNotFoundException: allowed
        return parse(text);
    }

    private str readAll(str path) {           // blueprintless: throws set inferred
        return Files.readAllText(path);       // {FileNotFoundException}
    }

    private Config parse(str text) { ... }    // inferred {ParseException}
}
```

### Before Exceptions Exist

`try`/`catch` arrives in roadmap v2.1, after contracts. Until then, a contract violation prints its message and stack trace and aborts the program.

## Contract Violations: BluePrintException

Thrown automatically by the runtime when a contract check fails at runtime:

```blueprint
class Calculator : SafeMath {
    public f64 divide(f64 a, f64 b) {
        return a / b;
    }

    public void demonstrateContractViolation(f64 divisor) {
        try {
            f64 result = divide(10.0, divisor);  // Violates the precondition when divisor == 0.0
        } catch (BluePrintException e) {
            // "Precondition violated: b != 0.0"
            DefaultLogger.error("Contract violation: " + e.getMessage());
        }
    }
}
```

`divide(10.0, 0.0)` with a literal `0.0` would be a compile error instead, because the compiler can prove the violation.

> **Note**: Contract checking performance characteristics are conceptual, as the language implementation is not complete yet. Actual runtime performance will be determined during implementation.

## Defining Exceptions

```blueprint
class ValidationException : Exception {
    public str field;

    public ValidationException(str message, str field) {
        super(message);
        this.field = field;
    }
}

class DataProcessor {
    public str processFile(str filename) {
        try {
            str content = files.readFile(filename);
            return parseData(content);
        } catch (FileNotFoundException e) {
            DefaultLogger.error("File not found: " + filename);
            return "";
        } catch (IOException e) {
            DefaultLogger.error("Failed to read file: " + e.getMessage());
            throw e;
        } catch (ParseException e) {
            DefaultLogger.error("Invalid data format: " + e.getMessage());
            throw e;
        }
    }
}
```

## Exception Specifications in Blueprints

### Throws Clause
Blueprints can specify which exceptions methods may throw:

```blueprint
blueprint FileManager {
    public pure fileExists(filename) {
        input: filename: str;
        output: bool;
    }

    public readFile(filename) {
        input: filename: str;
        output: str;
        throws: IOException, FileNotFoundException;
    }
    
    public writeFile(filename, content) {
        input: filename: str, content: str;
        output: void;
        throws: IOException, SecurityException;
        ensures: fileExists(filename);
    }
}
```

### Exceptional Postconditions
Specify what must be true when specific exceptions are thrown:

```blueprint
blueprint BankAccount {
    public pure getBalance() {
        output: f64;
    }

    public withdraw(amount) {
        input: amount: f64;
        output: void;
        throws: InsufficientFundsException;
        requires: amount > 0.0;                 // a bug if violated, not an exception
        ensures: getBalance() == old(getBalance()) - amount;
        ensures: (throws InsufficientFundsException) ==>
                 (amount > old(getBalance()) && getBalance() == old(getBalance()));
    }
}

blueprint DatabaseManager {
    public pure recordExists(id) { input: id: i32; output: bool; }
    public pure recordData(id) { input: id: i32; output: str?; }
    public pure isConsistent() { output: bool; }

    public updateRecord(id, data) {
        input: id: i32, data: str;
        output: bool;
        throws: DatabaseException, NetworkException;
        requires: id > 0;
        ensures: (updateRecord == true) ==> (recordExists(id) && recordData(id) == data);
        ensures: (throws DatabaseException) ==> isConsistent();
        ensures: (throws NetworkException) ==> (old(recordData(id)) == recordData(id));
    }
}
```

An `ensures` clause of the form `(throws E) ==> P` is checked only when `E` escapes. All other `ensures` clauses are checked only on a normal return, so `getBalance() == old(getBalance()) - amount` above doesn't apply when `withdraw` throws.

## Try-Catch-Finally Blocks

### Basic Exception Handling

```blueprint
class FileProcessor {
    public str? processFile(str filename) {
        str? content = null;
        try {
            content = files.readFile(filename);
            str processed = transformData(content);
            files.writeFile(filename + ".processed", processed);
            return processed;
        } catch (IOException e) {
            DefaultLogger.error("IO error: " + e.getMessage());
            return null;
        } catch (TransformException e) {
            DefaultLogger.error("Transform error: " + e.getMessage());
            return content; // Return the original content
        } finally {
            // Cleanup code - always executed
            cleanup();
        }
    }
}
```

### Multiple Catch Blocks

```blueprint
class NetworkClient {
    public str fetchData(str url) {
        try {
            Connection conn = openConnection(url);
            return conn.getData();
        } catch (ConnectException e) {
            DefaultLogger.error("Failed to connect: " + e.getMessage());
            return getCachedData(url);
        } catch (TimeoutException e) {
            DefaultLogger.error("Request timed out: " + e.getMessage());
            return retryWithTimeout(url, 30);
        } catch (NetworkException e) {
            DefaultLogger.error("Network error: " + e.getMessage());
            throw e; // Re-throw for caller to handle
        } finally {
            closeConnection();
        }
    }
}
```

### Try-With-Resources

For automatic resource management:

```blueprint
class DatabaseExample {
    public List<str> queryDatabase(str sql) {
        try (DatabaseConnection conn = new DatabaseConnection();
             PreparedStatement stmt = conn.prepareStatement(sql)) {
            
            ResultSet results = stmt.executeQuery();
            List<str> data = new ArrayList<str>();
            
            while (results.next()) {
                data.add(results.getString(1));
            }
            
            return data;
        } catch (SQLException e) {
            DefaultLogger.error("Database error: " + e.getMessage());
            return new ArrayList<str>();
        }
        // Resources automatically closed here
    }
}
```

Rules:

- Each resource's type must implement [`AutoCloseable`](memory.md#try-with-resources-pattern), which is in `std.core`.
- Resources are closed in **reverse** order of declaration (`stmt`, then `conn`), when the block is left normally, by `return`, or by an exception. `catch` and `finally` blocks run after the resources are closed.
- A resource that is `null`-able is not allowed; resources are always non-null.
- If the block throws and `close()` throws too, the block's exception propagates, with the one from `close()` attached as `getSuppressed()`.

## Contract Violation Details

### Runtime Contract Checking

When contracts cannot be verified at compile time, they are checked at runtime:

```blueprint
blueprint FileReader {
    public pure fileExists(filename) {
        input: filename: str;
        output: bool;
    }

    public readFile(filename) {
        input: filename: str;
        output: str;
        requires: fileExists(filename);  // Runtime check with actual filename
    }
}

class SafeFileReader : FileReader {
    public str readFile(str filename) {
        // Runtime contract checking order:
        // 1. Check preconditions: fileExists(filename)
        // 2. Evaluate defaults (none here)
        // 3. Execute method implementation
        // 4. Check postconditions (none here)
        // 5. If any check fails, throw BluePrintException

        return files.readFile(filename);
    }
}
```

### Contract Violation Examples

```blueprint
class ContractDemo {
    public void demonstrateViolations() {
        SafeFileReader reader = new SafeFileReader();
        
        // reader.readFile(null);   // COMPILE ERROR: str is not nullable

        // Precondition violation
        try {
            str content = reader.readFile("nonexistent.txt");
        } catch (BluePrintException e) {
            // "Precondition violated: fileExists(filename)"
            DefaultLogger.error(e.getMessage());
        }
    }
}
```

## Error Propagation

### Exception Chaining

```blueprint
class ServiceLayer {
    public str processRequest(str request) {
        try {
            return dataLayer.getData(request);
        } catch (DatabaseException e) {
            // Chain exceptions to preserve stack trace
            throw new ServiceException("Failed to process request", e);
        }
    }
}

class ServiceException : Exception {
    private Exception cause;
    
    public ServiceException(str message, Exception cause) {
        super(message);
        this.cause = cause;
    }
    
    public Exception getCause() {
        return cause;
    }
}
```

### Exception Translation

```blueprint
blueprint DataAccessLayer {
    public getData(query) {
        input: query: str;
        output: str;
        throws: DataException;  // Abstracted exception type
    }
}

class DatabaseDataAccess : DataAccessLayer {
    public str getData(str query) {
        try {
            return database.executeQuery(query);
        } catch (SQLException e) {
            // Translate database-specific exception to layer-specific exception
            throw new DataException("Database query failed: " + query, e);
        } catch (ConnectionException e) {
            throw new DataException("Database connection failed", e);
        }
    }
}
```

## Best Practices

### 1. Exception Hierarchy Design
- Create specific exception types for different error categories
- Use inheritance to group related exceptions
- Include meaningful error messages and context

### 2. Blueprint Exception Specifications
- List every exception a method can throw in its blueprint's `throws` clause
- Never use an exception for a case that a `requires` clause already excludes
- Use exceptional postconditions to specify cleanup guarantees
- Don't catch BluePrintException unless absolutely necessary: it signals a bug, not an expected failure

### 3. Error Handling Strategies
- Handle exceptions at the appropriate level of abstraction
- Use try-with-resources for automatic resource cleanup
- Log exceptions with sufficient detail for debugging
- Fail fast - don't hide or suppress exceptions without good reason

### 4. Contract Design
- Design contracts that are verifiable and meaningful
- Use preconditions to validate inputs early
- Use postconditions to guarantee method behavior
- Consider exceptional cases in contract design

## Debugging and Diagnostics

### Stack Traces

> **Note**: The following error messages and stack traces are conceptual examples and not finalized. Actual error formats will be determined during language implementation.

BluePrint provides detailed stack traces similar to Java:

```
BluePrintException: Precondition violated: amount > 0.0
  Contract: BankAccount.withdraw(amount)
  Violation: amount = -100.0
  at BankAccount.withdraw(bank.bp:45)
  at ATM.processWithdrawal(atm.bp:23)
  at ATM.handleTransaction(atm.bp:15)
  at Application.main(app.bp:8)
```

### Contract Debugging

Enable detailed contract verification logging:

```bash
# Compile with contract debugging
blueprintc --debug-contracts --verbose-exceptions app.bp

# Runtime output:
# [CONTRACT] Checking precondition: amount > 0.0
# [CONTRACT] ✗ FAILED: amount = -100.0
# [CONTRACT] Throwing BluePrintException
```

### Exception Analysis

```blueprint
class DebugHelper {
    public static void analyzeException(Exception e) {
        DefaultLogger.error("Exception type: " + e.typeName());
        DefaultLogger.error("Message: " + e.getMessage());
        
        if (e instanceof BluePrintException) {
            BluePrintException bpe = (BluePrintException) e;
            DefaultLogger.error("Contract: " + bpe.getContractName());
            DefaultLogger.error("Violation details: " + bpe.getViolationDetails());
        }
        
        // Print full stack trace
        e.printStackTrace();
    }
}
```

This exception system provides both robust error handling for business logic and automatic contract verification, ensuring program reliability while maintaining clear separation of concerns.
