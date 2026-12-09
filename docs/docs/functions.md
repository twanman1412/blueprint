# Methods

In BluePrint, methods can be declared in three ways:
1. **Blueprint-specified methods**: Declared in blueprints with contracts, implemented in classes
2. **Blueprintless methods**: Directly implemented in classes without prior specification
3. **Built-in system methods**: Using standard library blueprints

## Method Declaration Approaches

### Blueprint-First Development

```blueprint
blueprint Calculator {
    public add(a, b) {
        input: a: f64, b: f64;
        output: f64;
        ensures: add == a + b;
    }
    
    public divide(numerator, denominator) {
        input:
            numerator: f64,
            denominator: f64;
        output: f64;
        requires: denominator != 0.0;
        ensures: divide * denominator == numerator;
    }
}

class SimpleCalculator : Calculator {
    public f64 add(f64 a, f64 b) {
        return a + b;
    }
    
    public f64 divide(f64 numerator, f64 denominator) {
        return numerator / denominator;
    }
}
```

### Blueprintless Development

For simple utilities or system methods that don't need behavioral contracts:

```blueprint
class StringUtils {
    public static str reverse(str text) {
        char[] chars = text.toChars();
        for (u32 i = 0; i < chars.length / 2; i++) {
            char temp = chars[i];
            chars[i] = chars[chars.length - 1 - i];
            chars[chars.length - 1 - i] = temp;
        }
        return str.fromChars(chars);
    }

    public static bool isBlank(str? text) {
        return text == null || text.trim().length == 0;
    }
}
```

Blueprintless methods have no contracts, and the exceptions they throw are not checked against a list: the compiler infers the set of exceptions each one can throw. That set is still checked wherever it reaches the implementation of a blueprint method, whose `throws` clause limits what may escape. See [Exception Handling](exceptions.md#checked-exceptions-and-blueprints).

### Using Built-in System Blueprints

```blueprint
class ArgumentPrinter : Application {
    public static void main(str[] args) {
        if (args.length == 0) {
            DefaultLogger.warn("No arguments provided");
            return;
        }
        
        for (str arg : args) {
            DefaultLogger.log("Argument: " + arg);
        }
    }
}

abstract class StudentList : List<Student> {   // abstract: not every List method is implemented here
    private ArrayList<Student> students = new ArrayList<Student>();

    // List.get requires index < length(), so no manual bounds check is needed:
    // an out-of-range call is a contract violation at the call site.
    public Student get(u32 index) {
        return students.get(index);
    }

    public void add(Student student) {
        students.add(student);
    }

    public u32 length() {
        return students.length();
    }

    // ... other required methods
}

class FileProcessor : AutoCloseable {
    private InputStream stream;
    private bool closed = false;
    
    public void processFile() {
        try {
            while (true) {
                i32 data = stream.read();
                if (data == -1) break;
                // Process data
            }
        } catch (IOException e) {
            throw new ProcessingException("Failed to read file", e);
        }
    }
    
    public void close() {
        if (!closed) {
            try {
                stream.close();
            } catch (IOException e) {
                // Log error but don't throw
            }
            closed = true;
        }
    }
    
    public bool isClosed() {
        return closed;
    }
}
```

## Method Implementation in Classes

### Method Implementation

```blueprint
class Calculator : MathUtils {
    private f64 memory = 0.0;
    
    public f64 sqrt(f64 x) {
        // Newton's method implementation
        f64 guess = x / 2.0;
        for (u32 i = 0; i < 10; i++) {
            guess = (guess + x / guess) / 2.0;
        }
        return guess;
    }
    
    public u64 factorial(u32 n) {
        if (n == 0) return 1;
        u64 result = 1;
        for (u32 i = 1; i <= n; i++) {
            result *= i;
        }
        return result;
    }
    
    public static f64 add(f64 a, f64 b) {
        return a + b;
    }
    
    public void addToMemory(f64 value) {
        this.memory += value;
    }
}
```

## Generic Methods

### Generic Blueprint Methods

```blueprint
blueprint Mappable<T> : Iterable<T> {
    public pure length() {
        output: u32;
    }

    public map<U>(transform) {
        input: transform: Function<T, U>;
        output: Mappable<U>;
        ensures: map.length() == this.length();
    }
    
    public filter(predicate) {
        input: predicate: pure Function<T, bool>;
        output: Mappable<T>;
        ensures: filter.length() <= this.length();
        ensures: forall item in filter ==> predicate(item);
    }
}
```

`predicate` is called inside a contract, so its type is `pure Function<T, bool>`: only pure function values may be called in contracts. A lambda is pure when its body is. `transform` is never called in a contract and can be any function.

### Generic Implementation

```blueprint
class SimpleList<T> : Mappable<T> {
    private T?[] items = new T?[16];   // T may have no zero value, so the slots are nullable
    private u32 count = 0;

    public pure u32 length() {
        return count;
    }

    public Mappable<U> map<U>(Function<T, U> transform) {
        SimpleList<U> result = new SimpleList<U>();
        for (T item : this) {
            result.add(transform(item));
        }
        return result;
    }
    
    public Mappable<T> filter(pure Function<T, bool> predicate) {
        SimpleList<T> result = new SimpleList<T>();
        for (T item : this) {
            if (predicate(item)) {
                result.add(item);
            }
        }
        return result;
    }

    public void add(T item) { ... }
    public Iterator<T> iterator() { ... }   // required by Iterable<T>
}
```

## Method Types and Higher-Order Methods

### Method Type Declarations

```blueprint
// Function<A, B, ..., R>: the last type argument is the return type
// Function<T, bool>     takes a T and returns a bool
// Function<T, T, i32>   takes two Ts and returns an i32

blueprint Algorithms {
    // Sort by the type's own order: any T with <, <=, ... (see Operations)
    public sort<T : Ord<self>>(array) {
        input: array: T[];
        output: void;
        ensures: forall i in 1..array.length ==> array[i - 1] <= array[i];
    }

    // Sort by a custom order
    public sortBy<T>(array, comparator) {
        input:
            array: T[],
            comparator: pure Function<T, T, i32>;
        output: void;
        ensures: forall i in 1..array.length ==>
                 comparator(array[i - 1], array[i]) <= 0;
    }
}
```

### Lambda Expressions

```blueprint
class Example {
    public void demonstrateLambdas() {
        List<i32> numbers = ArrayList.of({1, 2, 3, 4, 5});   // no varargs: pass an array

        // Filter even numbers
        List<i32> evens = numbers.filter((i32 x) => x % 2 == 0);
        
        // Map to squares
        List<i32> squares = numbers.map((i32 x) => x * x);
        
        // Sort with custom comparator
        numbers.sortBy((i32 a, i32 b) => b - a);  // Descending order

        // Operations are functions too: pass + where a Function is expected
        i32 total = numbers.reduce(0, i32.sumL);
    }
}
```

## Method Overloading

A class may declare several methods with the same name if their parameter types differ. A call picks the candidate that matches exactly. Otherwise, among the candidates that need at most one lossless widening per argument, it picks the most specific one: the one whose parameter types each widen to those of every other candidate, so `f(i32)` beats `f(f64)` for an `i16` argument. Without a single most specific candidate the call is an ambiguity error, never a silent choice. A literal argument takes the parameter's type if its value fits. Return types never distinguish overloads (except for [`cast`](operators.md#conversions-on-your-own-types)). There are no default parameter values, named arguments or varargs.

Overloads may return different types, as long as their parameter types differ:

```blueprint
class Shop {
    public Wallet find(i32 id) { ... }      // an object
    public i32 find(str name) { ... }       // a number
}

i32 coins = shop.find(7).coins;             // find(i32): the argument types choose
i32 count = shop.find("Ann");               // find(str)
```

> **Implementation status:** until the compiler infers the types of expressions before generating code (planned for v0.4), overloads with the same number of parameters must all return objects of the same class, or all return primitive types. `Shop` above is rejected for now.

> **Operators are not overloaded by name.** To give a type `+`, `==` or `[]`, implement the matching operation blueprint (`Sum<T>`, `Eq<T>`, `Index<K, V>`) and its static method. See [Operations](operators.md).

### Explicit Overload Sets in Blueprints

Use explicit overload syntax to define multiple signatures for the same logical operation:

```blueprint
blueprint NumberFormatter {
    public format {
        overload (value: i32) {
            output: str;
        }
        
        overload (value: f64, precision: u32) {
            output: str;
            requires: precision <= 10;
        }
        
        overload (value: bool) {
            output: str;
            ensures: format == "true" || format == "false";
        }
    }
}

class DecimalFormatter : NumberFormatter {
    // Implicit mapping - compiler matches signatures automatically
    public str format(i32 value) {
        return value.toString();
    }

    public str format(f64 value, u32 precision) {
        return value.format(precision);
    }
    
    public str format(bool value) {
        return value ? "true" : "false";
    }
}
```

### Error Handling in Overloaded Methods

Different overloads can have different error specifications:

```blueprint
blueprint DataParser {
    public parse {
        overload (text: str) {
            output: Data;
            throws: ParseException;
        }
        
        overload (file: File) {
            output: Data;
            throws: IOException, ParseException;
            requires: file.exists();
        }
        
        overload (stream: InputStream) {
            output: Data;
            throws: IOException, ParseException;
            requires: !stream.isClosed();
            ensures: stream.isClosed();
        }
    }
}
```

## Async Methods

### Async Blueprint Declaration

```blueprint
blueprint WebService {
    public async fetchData(url) {
        input: url: str;
        output: Future<str>;
        requires: url.startsWith("http");
    }
    
    public async processData(data) {
        input: data: str;
        output: Future<ProcessedData>;
    }
}
```

An async method returns a `Future<T>`. Its call starts the work immediately (see [Concurrency](concurrency.md#async-and-await)). Its contracts are written against the value, not the future:

- `requires` is checked when the method is called, before the future is returned.
- In `ensures`, the method's name stands for the completed `T`, so `ensures: fetchData.length > 0` is checked when the future completes. A violation fails the future, and `await` rethrows it.
- `async void` methods are fire-and-forget and have no result to check.

### Async Implementation

```blueprint
class HttpService : WebService {
    public async Future<str> fetchData(str url) {
        HttpClient client = new HttpClient();
        HttpResponse response = await client.get(url);
        return response.body();
    }
    
    public async Future<ProcessedData> processData(str data) {
        // Simulate async processing
        await Future.delay(100);   // suspends this task; Thread.sleep would block the worker thread
        return new ProcessedData(data.toUpperCase());
    }
    
    public async void demonstrateUsage() {
        str data = await fetchData("https://api.example.com/data");
        ProcessedData result = await processData(data);
        DefaultLogger.log(result);   // ProcessedData : Printable
    }
}
```
