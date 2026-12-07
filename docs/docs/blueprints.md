# Blueprint Specifications

Blueprints are BluePrint's core feature. They define behavioral contracts for classes, methods and [operations](operators.md), similar to JML but as a first-class language construct.

A blueprint must never contradict itself. Everything a blueprint allows, including its default values, has to satisfy its own preconditions and postconditions. This is what makes blueprints verifiable.

**How contracts are enforced.** The compiler reports a contract violation as a compile error only when it can **prove** the violation, for example because a constant breaks a postcondition or a default can never be reached. Everything it cannot prove either way becomes a runtime check, without a warning. Checks that the compiler proves always hold are removed. A better verifier therefore makes programs faster and catches more bugs earlier, but never rejects a program that was correct.

## Basic Blueprint Syntax

### Blueprint Declaration Structure

```blueprint
blueprint BlueprintName {
    public methodName(param1, param2) {
        input:
            param1: Type1,
            param2: Type2;
        output: ReturnType;
        requires: precondition_expression;
        default: condition ==> value;
        ensures: postcondition_expression;
    }
}
```

### Blueprint Components

#### Input Specification
Defines the parameters and their types:
```blueprint
input:
    x: f64,
    y: f64,
    name: str;
```

Parameters are non-null unless their type is nullable (`str?`), so a contract never needs `requires: x != null`. See [Null Safety](types.md#null-safety).

#### Output Specification
Defines the return type:
```blueprint
output: f64;        // Single return value
output: void;       // No return value (the same as leaving output out)
```

#### Throws Specification
Defines what exceptions can be thrown:
```blueprint
throws: IOException, ParseException;
throws: NetworkException;
// No throws clause: the method may not let any exception escape
```

Bugs, such as a broken precondition, are not listed here: they are contract violations (see [Exception Handling](exceptions.md)).

#### Requires Clause (Preconditions)
Specifies what must be true when the method is called:
```blueprint
requires: x > 0.0 && y > 0.0;
requires: name != "";
requires: index < this.size();
```

#### Ensures Clause (Postconditions)
Specifies what must be true when the method returns normally (no exception):
```blueprint
ensures: sqrt >= 0.0;                          // the method's name is its result
ensures: this.size() == old(this.size()) + 1;
ensures: getBalance() == old(getBalance()) - amount;
```

Inside `ensures`, the method's own name stands for the value it returns. `old(e)` evaluates `e` when the method is entered and keeps that value for the postcondition. For an object, it keeps the reference, not a copy: write `old(list.size())`, not `old(list).size()`. `old` is only allowed in `ensures`.

#### Default Values
Specifies default return values for certain inputs, eliminating the need for redundant base case checking. Defaults are only considered for inputs that already satisfy `requires`, and their values must satisfy `ensures` (see [Defaults Must Keep the Contract](#defaults-must-keep-the-contract)):
```blueprint
default: n <= 0 ==> 0;
default: n == 1 ==> 1;
default: text.isEmpty() ==> "";
```

The first top-level `==>` separates the condition from the value. A condition that itself contains an implication needs parentheses: `default: (a ==> b) ==> 0;`.

#### Pure Methods
Declares that a method has no side effects. Only pure methods can be called from contracts (see [Pure Methods](#pure-methods)):
```blueprint
public pure getBalance() {
    output: fr64;
}
```

#### Exceptional Postconditions
Specifies what must be true when specific exceptions are thrown:
```blueprint
ensures: (throws IOException) ==> (size() == old(size()));
ensures: (throws ParseException) ==> (getState() == old(getState()));
```

An `ensures` clause of the form `(throws E) ==> P` is checked only when an exception of type `E` (or a subtype) escapes. Every other `ensures` clause is checked only when the method returns normally.

#### Invariants
Specifies what must hold for every object of an implementing class, between calls:
```blueprint
invariant: getBalance() >= 0.0;
```
See [Class Invariants](#class-invariants).

#### Constructor Specifications
Specifies a constructor that every implementing class must have, with its contract:
```blueprint
public new(owner, initialDeposit) {
    input:
        owner: str,
        initialDeposit: fr64;
    requires: owner != "" && initialDeposit >= 0;
    ensures: getBalance() == initialDeposit;
}
```
See [Constructor Specifications](#constructor-specifications-1).

### Simple Blueprint Example

```blueprint
blueprint BankAccount {
    public deposit(amount) {
        input: amount: f64;
        output: void;
        requires: amount > 0.0;
        ensures: getBalance() == old(getBalance()) + amount;
    }
    
    public withdraw(amount) {
        input: amount: f64;
        output: bool;
        requires: amount > 0.0;
        ensures: (withdraw == true) ==> (getBalance() == old(getBalance()) - amount);
        ensures: (withdraw == false) ==> (getBalance() == old(getBalance()));
    }
    
    public pure getBalance() {
        output: f64;
        ensures: getBalance >= 0.0;
    }
}
```

### What a Contract May Reference

Blueprints have no fields, so contracts are written in terms of what the blueprint itself declares. A contract may use:

- the method's **parameters**, and its **result** (the method's name, in `ensures`);
- `old(...)` (in `ensures`) and `this` (in instance methods);
- **pure methods** declared in the blueprint or one of its ancestors, such as `getBalance()` above;
- **pure methods of the parameters' types**, such as `text.isEmpty()` or `items.length`, and pure static methods of other types (`Arrays.arraySum(amounts)`);
- constants, operators, `implements` tests and [quantifiers](#quantifiers).

A field of the implementing class is never visible to a contract, because a blueprint can't know it exists. To talk about state, the blueprint declares a pure getter (`getBalance()`), which every implementing class must provide.

## Blueprint vs Blueprintless Classes

### Blueprintless Classes
Some classes, particularly system entry points and simple utilities, may not need behavioral contracts:

```blueprint
// Simple class: Application only requires main, with no contracts
class HelloWorld : Application {
    public static void main(str[] args) {
        DefaultLogger.log("Hello, World!");
    }
}

class Utilities {
    public static str getCurrentTime() {
        return DateTime.now().toString();
    }
}
```

### Classes with Blueprint Contracts
Most classes should implement blueprints for reliability and documentation:

```blueprint
blueprint Calculator {
    public add(a, b) {
        input: a: f64, b: f64;
        output: f64;
        ensures: add == a + b;
    }
}

class SimpleCalculator : Calculator {
    public f64 add(f64 a, f64 b) {
        return a + b;
    }
}
```

## Method Overloading in Blueprints

Since blueprints define behavioral contracts separately from implementation signatures, method overloading uses explicit overload syntax.

### Explicit Overload Sets

Define multiple signatures for the same logical operation using explicit overload syntax:

```blueprint
blueprint Printer {
    public print {
        overload (value: i32) {
            output: void;
        }
        
        overload (text: str) {
            output: void;
        }
        
        overload (value: f64, precision: u32) {
            output: void;
            requires: precision <= 10;
        }
    }
}

class ConsolePrinter : Printer {
    public void print(i32 value) {
        DefaultLogger.log(value.toString());
    }
    
    public void print(str text) {
        DefaultLogger.log(text);
    }
    
    public void print(f64 value, u32 precision) {
        DefaultLogger.log(value.format(precision));
    }
}
```

### Implicit Signature Mapping

The compiler automatically maps implementation methods to blueprint overloads based on exact signature matching - no naming tricks required:

```blueprint
blueprint Calculator {
    public compute {
        overload (a: f64, b: f64) {
            output: f64;
            ensures: compute == a + b;
        }
        
        overload (values: f64[]) {
            output: f64;
            requires: values.length > 0;
        }
    }
}

class BasicCalculator : Calculator {
    // Automatically maps to first overload
    public f64 compute(f64 a, f64 b) {
        return a + b;
    }
    
    // Automatically maps to second overload  
    public f64 compute(f64[] values) {
        f64 sum = 0.0;
        for (f64 value : values) {
            sum += value;
        }
        return sum;
    }
}
```

## Advanced Blueprint Features

### Default Values and Base Cases

Default values provide automatic return values for specific conditions, **completely bypassing the implementation code** when matched. The relationship is simple:

**If a default condition matches → return that value immediately, skip implementation**  
**If no default matches → run the implementation code**

```blueprint
blueprint MathUtils {
    public pure fibonacci(n) {
        input: n: u32;
        output: u32;
        default: n == 0 ==> 0;      // If n == 0, return 0 (skip implementation)
        default: n == 1 ==> 1;      // If n == 1, return 1 (skip implementation)
        default: n == 2 ==> 1;      // If n == 2, return 1 (skip implementation)
        ensures: (n > 2) ==> (fibonacci == fibonacci(n-1) + fibonacci(n-2));
    }
}

class MathCalculator : MathUtils {
    public u32 fibonacci(u32 n) {
        // This implementation code ONLY runs when n > 2
        // For n = 0, 1, or 2, defaults handle it automatically
        return fibonacci(n - 1) + fibonacci(n - 2);
    }
}

// Execution examples:
// fibonacci(0) → default matches, returns 0, implementation never runs
// fibonacci(1) → default matches, returns 1, implementation never runs  
// fibonacci(5) → no default matches, implementation runs with recursive calls
```

This eliminates tedious base case checking in implementations - the blueprint handles edge cases declaratively. It works because `requires`, `default` and `ensures` apply to **every** call of the method, including recursive calls from its own implementation: `fibonacci(n - 1)` with `n - 1 == 1` returns the default too.

#### Multiple Default Priority Rules

When multiple defaults could apply, the **first matching default** is used (top-to-bottom order):

```blueprint
blueprint StringProcessor {
    public processString(text) {
        input: text: str;
        output: str;
        default: text.length == 0 ==> "empty";                // Priority 1
        default: text.length == 1 ==> text.toUpperCase();     // Priority 2
        ensures: processString.length > 0;
    }
}

// Usage examples:
// processString("")      → "empty"   (matches first default)
// processString("a")     → "A"       (matches second default)
// processString("hello") → [implementation code runs]
```

**Important**: If the desired behavior requires different ordering, the programmer must adjust the default order accordingly.

### Defaults Must Keep the Contract

Defaults are part of the blueprint, so they follow its rules. A blueprint that could break its own contract through a default can't be verified, so the compiler rejects it:

1. **Defaults only see valid inputs.** `requires` is checked first, so a default is only considered for inputs that satisfy every precondition. A default proven unreachable (its condition can never hold together with `requires`) is a compile error.
2. **Default values satisfy `ensures`.** A default value is a return value like any other, and postconditions are checked against it. A default value proven to break `ensures` is a compile error; otherwise the check runs at runtime like any other postcondition.

```blueprint
blueprint BadDefaults {
    public describe(count) {
        input: count: i32;
        output: str;
        requires: count > 0;
        default: count == 0 ==> "none";     // COMPILE ERROR: unreachable, requires count > 0
        default: count == 1 ==> "";         // COMPILE ERROR: "" violates ensures
        ensures: describe.length > 0;
    }
}
```

```
Error: Unreachable default in BadDefaults.describe()
  Default:  count == 0 ==> "none"
  Conflict: requires: count > 0
  Suggestion: Remove the default, or weaken the precondition to count >= 0
```

> **Note**: Error messages shown in this documentation are not finalized, as the language implementation is not complete yet.

To give an input a default value, the precondition must allow that input. In the example above, `requires: count >= 0` together with `default: count == 0 ==> "none"` is valid.

## Pure Methods

A method marked `pure` has **no side effects**: calling it changes nothing that existed before the call. Like `requires` and `ensures`, purity is part of the contract. It is written as a modifier:

```blueprint
blueprint Account {
    public pure getBalance() {
        output: fr64;
    }

    public deposit(amount) {
        input: amount: fr64;
        output: void;
        requires: amount > 0;
        ensures: getBalance() == old(getBalance()) + amount;
    }
}
```

### What a pure method may do

| Allowed | Not allowed |
|---------|-------------|
| Read parameters, fields and other state | Assign to fields of existing objects or to static fields |
| Create new objects and modify them | Modify arrays or objects it did not create |
| Assign to its own local variables | Call methods that are not pure, such as logging or other I/O |
| Call other pure methods, including every operator except `c[k] = v` | Declare `throws` (a contract must always produce a value) |
| Be `synchronized`, so it can read consistently | Use `await` |

The compiler checks purity on the body of every implementation, with no runtime cost. The rules in detail:

- **Purity is declared, never guessed.** `pure` is part of a method's API: a method is pure because it, or the blueprint method it implements, says so. A getter that contracts should be able to call must be marked `pure`, even if its body obviously has no side effects. A method without a blueprint can be marked `pure` directly (`public static pure i32 square(i32 x)`).
- **Overrides keep purity.** An override of a pure method must itself be pure.
- **Constructors** are not virtual, so their purity is inferred: a constructor is pure when it only assigns fields of `this` and makes pure calls. A pure method may only call pure constructors.
- **No destructors.** A pure method may not create objects of a class that has a destructor, because the destructor would run a side effect when the object is released.
- **Reference counts don't count.** Copying and dropping references updates reference counts, which is not a side effect.
- **Function values.** A function value can be called in pure code only if its type is `pure Function<...>`. A lambda is pure when its body is.

### Contracts can only call pure methods

Every method called in a `requires`, `ensures`, `default` or `invariant` clause must be pure. This guarantees that checking a contract can never change what a correct program does, so removing runtime checks with `--contracts=off` changes nothing for a program that never violates a contract.

```
Error: Contract calls a method with side effects
  Contract: requires: queue.poll() != null
  Method:   Queue.poll() is not pure (it removes an element)
  Suggestion: Use a pure method such as queue.peek()
```

> **Note**: Error messages shown in this documentation are not finalized, as the language implementation is not complete yet.

### Pure helpers in contracts

Because contracts can call any pure method, reusable logic can move out of contracts into ordinary, tested methods. Those methods are themselves specified by blueprints:

```blueprint
blueprint ArrayMath {
    public static pure arraySum<T : Sum<self>>(arr) {
        input: arr: T[];
        output: T;
        requires: arr.length > 0;
    }
}

class Arrays : ArrayMath {
    public static T arraySum<T : Sum<self>>(T[] arr) {
        T total = arr[0];
        for (u32 i = 1; i < arr.length; i++) {
            total = total + arr[i];      // assigns a local and calls the pure +: allowed
        }
        return total;
    }
}

blueprint Payroll {
    public payOut(amounts) {
        input: amounts: i32[];
        output: void;
        requires: amounts.length > 0;
        requires: Arrays.arraySum(amounts) > 0;   // a pure call inside a contract
    }
}
```

A pure call inside a contract must meet that method's own preconditions. Clauses are evaluated top to bottom, so `amounts.length > 0` above guards the `arraySum` call. The compiler also uses the postconditions of pure methods as known facts when it verifies contracts statically.

## When Contracts Are Checked

| Clause | Checked |
|--------|---------|
| `requires` | On entry to **every** call, including recursive calls and calls on `this` |
| `default` | After `requires`, on every call; the first matching default is the result |
| `ensures` | On every normal return, including returns from a default. `(throws E) ==> P` clauses only when `E` escapes |
| `invariant` | After every constructor, and before and after every call from **outside** the object. Calls on `this` from inside a method don't check invariants, so a method may break an invariant temporarily while it works |
| Constructor `requires` / `ensures` | On entry to / exit from the constructor, see [Constructor Specifications](#constructor-specifications-1) |

A violated clause throws `BluePrintException`. Until exceptions can be caught (roadmap v2.1), a violation prints its message and aborts the program.

## Compilation Model

### Blueprint Processing

Blueprints are not compiled as separate units. Instead, they function like C++ header files:

1. **Blueprint Parsing**: Blueprint files are parsed to extract contract information
2. **Contract Verification**: The compiler looks for blueprints it can prove inconsistent (unreachable defaults, defaults that break postconditions, combined contracts that can never be met)
3. **Contract Injection**: Relevant contract parts are injected into implementing classes during compilation
4. **Implementation Verification**: The compiler reports implementations it can prove wrong, and removes checks it can prove always hold. Everything else is checked at runtime
5. **Code Generation**: Final executable code includes both implementation and the remaining contract checks

### Contract Injection Example

Here's a detailed example showing exactly what gets injected during compilation:

```blueprint
// fibonacci.bpf - Blueprint specification
blueprint MathUtils {
    public pure fibonacci(n) {
        input: n: i32;
        output: i32;
        requires: n >= 0;
        default: n == 0 ==> 0;
        default: n == 1 ==> 1;
        ensures: fibonacci >= 0;
    }
}

// calculator.bp - Implementation class
class Calculator : MathUtils {
    public i32 fibonacci(i32 n) {
        return fibonacci(n - 1) + fibonacci(n - 2);
    }
}

// What the compiler actually generates (conceptual):
class Calculator : MathUtils {
    public i32 fibonacci(i32 n) {
        // 1. INJECTED: Precondition checks
        assert(n >= 0, "Precondition violated: n >= 0");

        i32 result;
        if (n == 0) {
            // 2. INJECTED: Defaults, first match wins
            result = 0;
        } else if (n == 1) {
            result = 1;
        } else {
            // 3. ORIGINAL: Implementation code (only runs if no default matches)
            result = fibonacci(n - 1) + fibonacci(n - 2);
        }

        // 4. INJECTED: Postcondition checks, for defaults and implementation alike
        assert(result >= 0, "Postcondition violated: fibonacci >= 0");
        return result;
    }
}
```

**Key Points:**
- **Preconditions** are checked first, before any default or code runs
- **Default values** are evaluated in order. The first match wins and skips the implementation
- **Implementation code** only executes if no default condition is met
- **Postconditions** are verified for every result, including default values. For constant defaults the compiler proves them at compile time, so no runtime check remains

### Compile-Time and Runtime Verification

The compiler verifies contracts statically when it can, and falls back to runtime checks otherwise:

```blueprint
class BadImplementation : MathUtils {
    public i32 fibonacci(i32 n) {
        return -1;  // COMPILE ERROR: -1 always violates "ensures: fibonacci >= 0"
    }
}

class RuntimeChecked : MathUtils {
    public i32 fibonacci(i32 n) {
        i32 result = complexCalculation(n);  // Can't verify statically
        return result;                       // Runtime check: assert(result >= 0)
    }
}
```

> **Note**: Error messages shown in this documentation are not finalized, as the language implementation is not complete yet.

### Error Reporting

> **Note**: The following error messages are conceptual examples and not finalized. Actual compiler error messages will be determined during language implementation.

#### Compile-Time Contract Violations
```
Error: Contract violation in BadImplementation.fibonacci()
  Contract: ensures: fibonacci >= 0
  Violation: Method always returns -1
  Location: calculator.bp:15:16
  Suggestion: Ensure all return paths satisfy the postcondition
```

#### Runtime Contract Violations  
```
BluePrintException: Precondition violated in Calculator.fibonacci()
  Contract: requires: n >= 0
  Violation: n = -5
  Call Stack:
    at Calculator.fibonacci(calculator.bp:12)
    at Application.main(app.bp:8)
```

### Debug Mode

Enable detailed contract checking information:

```bash
# Compile with contract debugging
blueprintc --debug-contracts calculator.bp

# Output shows all contract checks:
# Checking precondition: n >= 0 ✓
# Checking default: n == 0 ✗  
# Checking default: n == 1 ✗
# Executing implementation code
# Checking postcondition: fibonacci >= 0 ✓
```

### Fractional Type Support in Blueprints

```blueprint
blueprint FractionalMath {
    public divide(numerator, denominator) {
        input:
            numerator: i32,
            denominator: i32;
        output: fr64;
        requires: denominator != 0;
        default: numerator == 0 ==> 0;
        default: denominator == 1 ==> numerator;      // i32 widens to fr64
        ensures: divide * denominator == numerator;   // exact: no rounding
    }
    
    public pure isWhole(frac) {
        input: frac: fr64;
        output: bool;
        ensures: isWhole <==> frac.denominator == 1;
    }
}
```

`numerator / denominator` would be integer division here, because both are `i32` variables: only constant expressions like `1/2` are exact fractions. Fractions are always stored in lowest terms, so their read-only `numerator` and `denominator` fields never share a factor.

### Error Handling in Blueprints

```blueprint
blueprint FileManager {
    public pure fileExists(filename) {
        input: filename: str;
        output: bool;
    }

    public pure fileContent(filename) {
        input: filename: str;
        output: str;
        requires: fileExists(filename);
    }

    public pure hasWritePermission(filename) {
        input: filename: str;
        output: bool;
    }

    public readFile(filename) {
        input: filename: str;
        output: str;
        throws: IOException, FileNotFoundException;
        requires: !filename.isEmpty();
        ensures: (throws FileNotFoundException) ==> (!fileExists(filename));
        ensures: (throws IOException) ==> (fileExists(filename));
    }
    
    public writeFile(filename, content) {
        input:
            filename: str,
            content: str;
        output: void;
        throws: IOException, SecurityException;
        ensures: fileExists(filename) && fileContent(filename) == content;
        ensures: (throws SecurityException) ==> (!hasWritePermission(filename));
    }
}

blueprint BankAccount {
    public pure getBalance() {
        output: f64;
    }

    public withdraw(amount) {
        input: amount: f64;
        output: void;
        throws: InsufficientFundsException;
        requires: amount > 0.0;     // a non-positive amount is a contract violation, not an exception
        ensures: getBalance() == old(getBalance()) - amount;    // normal return only
        ensures: (throws InsufficientFundsException) ==>
                 (amount > old(getBalance()) && getBalance() == old(getBalance()));
    }
}
```

### Method Overloading with Different Error Specifications

```blueprint
blueprint DataProcessor {
    public process {
        overload (data: str) {
            output: ProcessedData;
            throws: ParseException;
        }
        
        overload (data: u8[]) {
            output: ProcessedData;
            throws: IOException, CorruptDataException;
            requires: data.length > 0;
        }
        
        overload (data: InputStream) {
            output: ProcessedData;
            throws: IOException, TimeoutException;
            ensures: data.isClosed();
        }
    }
}
```

### Old Values
Reference previous values in postconditions:
```blueprint
blueprint Stack<T> {
    public pure size() {
        output: u32;
    }

    public pure top() {
        output: T;
        requires: size() > 0;
    }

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
        ensures: pop == old(top());
    }
}
```

### Conditional Postconditions
```blueprint
blueprint Search {
    public find(array, target) {
        input:
            array: i32[],
            target: i32;
        output: i32;
        ensures: find >= -1 && find < array.length;
        ensures: (find >= 0) ==> (array[(u32) find] == target);
        ensures: (find == -1) ==> (forall x in array ==> x != target);
    }
}
```

### Quantifiers

Quantifiers range over anything [iterable](types.md#ranges-and-iteration): a range of indices (`forall i in 0..n ==> P`) or the elements of a collection (`forall x in items ==> P`). `exists` has the same forms (`exists x in items ==> P`). The ranges are the same as in `for` loops: `0..n` excludes `n`, `0..=n` includes it.

```blueprint
blueprint Sorting {
    public sort(array) {
        input: array: i32[];
        output: void;
        ensures: forall i in 1..array.length ==> array[i - 1] <= array[i];
        ensures: array.length == old(array.length);
    }
}
```

A bounded quantifier is checked at runtime by iterating, so it costs time proportional to the range. An **unbounded** quantifier over every value of a type, `forall x: T ==> P`, can't be checked at runtime. It is allowed in `ensures` and `invariant` clauses as a **law**: never checked at runtime, used by the static verifier as a known fact, and listed by `--debug-contracts`:

```blueprint
ensures: forall x: self ==> sumL(sumL(l, r), x) == sumL(l, sumL(r, x));   // associativity law
```

### Class Invariants
```blueprint
blueprint BankAccount {
    invariant: getBalance() >= 0.0;
    invariant: getAccountNumber() > 0;

    public pure getBalance() { output: f64; }
    public pure getAccountNumber() { output: u64; }
    
    public withdraw(amount) {
        input: amount: f64;
        output: bool;
        requires: amount > 0.0;
        ensures: (withdraw == false) ==> (getBalance() == old(getBalance()));
    }
}
```

Invariants are checked at the end of every constructor, and before and after every call made from outside the object. A method may call other methods on `this` while an invariant is temporarily broken; only the state seen from outside must be valid.

### Constructor Specifications

A blueprint can't see fields, so without help it couldn't constrain how objects are created. A **constructor specification** fixes a constructor signature and its contract for every implementing class:

```blueprint
blueprint Account {
    public new(owner, initialDeposit) {
        input:
            owner: str,
            initialDeposit: fr64;
        requires: owner != "";
        requires: initialDeposit >= 0;
        ensures: getBalance() == initialDeposit;
    }

    public pure getBalance() { output: fr64; }
}

class SavingsAccount : Account {
    private str owner;
    private fr64 balance;

    public SavingsAccount(str owner, fr64 initialDeposit) {   // required by Account.new
        this.owner = owner;
        this.balance = initialDeposit;
    }

    public pure fr64 getBalance() { return balance; }
}

Account a = new SavingsAccount("", 10);   // BluePrintException: Precondition violated: owner != ""
```

Rules:

- Every non-abstract implementing class must have a constructor with exactly the specified parameter types. A missing one is a compile error.
- The specification's `requires` is checked on entry to that constructor, and its `ensures` and the blueprint's invariants on exit.
- A constructor spec has no `output` (the result is the new object) and no `default`. It may have `throws`.
- `new` specs are not inherited by subclasses of an implementing class unless the subclass lists the blueprint itself. A blueprint that extends another inherits its `new` specs.
- A class may have other constructors as well. Those have only the invariant check at exit.

## Blueprint Inheritance

Blueprints can extend other blueprints. A method that a sub-blueprint repeats **adds** clauses to the inherited ones: every inherited `requires`, `ensures` and `default` still applies, so they don't need to be repeated.

```blueprint
blueprint Shape {
    public pure area() {
        output: f64;
        ensures: area >= 0.0;
    }
    
    public pure perimeter() {
        output: f64;
        ensures: perimeter >= 0.0;
    }
}

blueprint Rectangle : Shape {
    public pure getWidth() { output: f64; }
    public pure getHeight() { output: f64; }

    public pure area() {
        output: f64;
        ensures: area == getWidth() * getHeight();   // in addition to area >= 0.0
    }
    
    public setWidth(w) {
        input: w: f64;
        output: void;
        requires: w > 0.0;
        ensures: getWidth() == w;
    }
}
```

The signature (`input`, `output`) of a repeated method must match the inherited one exactly.

### Combining Contracts from Several Blueprints

When a class implements several blueprints that specify the same method, it must satisfy **all** of their contracts. The same holds when a sub-blueprint repeats a method:

| Clause | Combined |
|--------|----------|
| `requires` | `req_A && req_B`: a call must satisfy every blueprint's precondition |
| `ensures` | `ens_A && ens_B`: the implementation must guarantee every postcondition |
| `default` | A's defaults first, then B's, in the order of the `:` list |
| `throws` | Only exceptions that **every** blueprint allows may escape |
| `invariant` | All invariants of all blueprints |

```blueprint
blueprint Bounded {
    public put(value) {
        input: value: i32;
        output: void;
        requires: value <= 100;
    }
}

blueprint Positive {
    public put(value) {
        input: value: i32;
        output: void;
        requires: value > 0;
    }
}

class Slot : Bounded, Positive {
    public void put(i32 value) { ... }    // requires: value <= 100 && value > 0
}

Bounded b = new Slot();
b.put(-5);   // BluePrintException: Precondition violated: value > 0 (from Positive)
```

A caller holding a `Bounded` reference can hit `Positive`'s precondition, which it can't see. This is the price of multiple contracts on one object, so the violation message always names the blueprint the failing clause came from. Combinations the compiler can prove contradictory are compile errors: preconditions that no call can satisfy (the method can never be called), or postconditions that no implementation can satisfy:

```
Error: Contradictory preconditions for Slot.put()
  From Bounded:  requires: value <= 100
  From Strict:   requires: value > 200
  No value of value satisfies both
```

## Generic Blueprints

```blueprint
blueprint Container<T> {
    public add(item) {
        input: item: T;
        output: void;
        ensures: this.contains(item);
        ensures: this.size() == old(this.size()) + 1;
    }
    
    public remove(item) {
        input: item: T;
        output: bool;
        ensures: (remove == true) ==> (!this.contains(item));
        ensures: (remove == true) ==> (this.size() == old(this.size()) - 1);
        ensures: (remove == false) ==> (this.size() == old(this.size()));
    }
    
    public pure contains(item) {
        input: item: T;
        output: bool;
    }
    
    public pure size() {
        output: u32;
    }
}
```

## Static Methods and the `self` Type

Blueprints can require **static** methods. Inside a blueprint, the type keyword `self` stands for the type that implements it, which lets a blueprint describe functions that take or return the implementing type without knowing its name:

```blueprint
blueprint Parseable {
    public static parse(text) {
        input: text: str;
        output: self;
        throws: ParseException;
    }
}

class Version : Parseable {
    public static self parse(str text) { ... }   // self = Version
}
```

Static blueprint methods exist so that generic code can call them through a **type parameter**:

```blueprint
public static List<T> parseAll<T : Parseable>(str[] texts) {
    List<T> out = new ArrayList<T>();
    for (str text : texts) {
        out.add(T.parse(text));   // allowed: the bound requires static parse
    }
    return out;
}
```

A static method can't be called through a **blueprint** name, because a blueprint has no implementation: `Parseable.parse(s)` is a compile error. Call it through a class (`Version.parse(s)`) or a type parameter (`T.parse(s)`). The standard library follows the same rule: `Math` is a class implementing the `MathFunctions` blueprint, so `Math.sqrt(x)` works.

### Operation Blueprints

The same mechanism defines every operator in the language. `Sum<T>` is a blueprint that inherits `SumL<T>` (requiring `static sumL(self l, T r)`) and `SumR<T>` (requiring `static sumR(T l, self r)`). The compiler rewrites `a + b` to whichever of the two applies. Because operators are blueprints, they can carry contracts too:

```blueprint
blueprint NonNegativeSum : Sum<self>, Ord<i32> {
    public static pure sumL(l, r) {
        input:
            l: self,
            r: self;
        output: self;
        requires: l >= 0 && r >= 0;
        ensures: sumL >= l && sumL >= r;
    }
}
```

See [Operations](operators.md) for the full operator catalogue, resolution rules, and scoped instances.

## Contract Checking

### Compile-time Verification
The BluePrint compiler reports a compile error only for violations it can prove. Everything else is checked at runtime, without a warning. How much the compiler can prove grows over time: early versions fold constants and track simple value ranges; a later version adds an SMT solver (see the roadmap). Either way, a correct program is never rejected:

```blueprint
blueprint BadMath {
    public badMax(a, b) {
        input:
            a: i32,
            b: i32;
        output: i32;
        ensures: badMax >= a && badMax >= b;
    }
}

class IncorrectMath : BadMath {
    public i32 badMax(i32 a, i32 b) {
        return a - b;  // Wrong for a = 0, b = 1. A COMPILE ERROR once the verifier finds that
                       // counterexample; until then, a runtime check catches it
    }
}

class MaybeBadMath : BadMath {
    public i32 badMax(i32 a, i32 b) {
        if (someComplexCondition()) {
            return a > b ? a : b;  // Correct implementation
        } else {
            return a - b;  // Runtime check (no warning): only wrong on some inputs
        }
    }
}

blueprint CorrectMath {
    public max(a, b) {
        input:
            a: i32,
            b: i32;
        output: i32;
        ensures: max >= a && max >= b;
        ensures: max == a || max == b;
    }
}

class ProperMath : CorrectMath {
    public i32 max(i32 a, i32 b) {
        return a > b ? a : b;  // Compiler can verify this satisfies the contract
    }
}
```

> **Note**: Error messages shown in this documentation are not finalized, as the language implementation is not complete yet.

### Runtime Verification
When compile-time verification isn't possible, contracts are checked at runtime with exact values:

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
        // Runtime contract checking:
        // 1. Check fileExists(filename) (precondition, needs the file system)
        // 2. Execute method
        // 3. If a check fails, throw BluePrintException

        return Files.readAllText(filename);
    }

    public pure bool fileExists(str filename) {
        return Files.exists(filename);
    }
}
```

### Contract Violation Handling

When a contract is violated at runtime, a `BluePrintException` is thrown:

```blueprint
class Example {
    public void demonstrateContractViolation() {
        SafeFileReader reader = new SafeFileReader();
        
        try {
            str content = reader.readFile("missing.txt"); // Violates precondition
        } catch (BluePrintException e) {
            DefaultLogger.error("Contract violation: " + e.getMessage());
            // Message might be: "Precondition violated: fileExists(filename)"
        }
    }
}
```

### Assertion Modes
- `--contracts=on`: All remaining runtime checks run. A violation throws `BluePrintException`, and an uncaught one terminates the program (default)
- `--contracts=off`: **All** runtime contract checks are removed, including the built-in ones of the standard library such as array bounds, integer overflow and division by zero. A program that would have violated a contract has **undefined behaviour** in such a build: an out-of-range index reads or writes arbitrary memory. Use it only for code that has been tested with contracts on. Contracts proven at compile time are unaffected, since they never needed a runtime check

`default` clauses are not checks: they are part of what a method computes, so they run in both modes.

> **Note**: Performance characteristics of contract checking are conceptual, as the language implementation is not complete yet. Actual performance impact will be determined during implementation.

> **See Also**: For a comprehensive example demonstrating blueprints in a real application, see [Comprehensive Web Service Example](examples.md#comprehensive-web-service-example) which shows blueprint contracts, exception handling, memory management, and concurrency working together.
