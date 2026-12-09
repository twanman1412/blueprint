# Memory Management

BluePrint manages memory automatically with **reference counting**, combined with RAII-style destructors for deterministic resource cleanup. A cycle collector reclaims reference cycles that reference counting alone cannot free.

## Reference-Counted Garbage Collection

The runtime tracks how many references exist to each object. When the count reaches zero, the object is destroyed **immediately and deterministically**, at that point in the program. There is no tracing garbage collector that walks every object: only the [cycle collector](#cycle-collection) pauses the program, to look at the objects that possible cycle roots reach.

Reference counts are updated **atomically**, so objects can be shared between threads safely. Copying and dropping references is not a side effect in the sense of [`pure`](blueprints.md#pure-methods).

Reference cycles (A refers to B, B refers to A) never reach zero on their own. A **cycle collector** finds and frees unreachable cycles. Objects freed this way still have their destructors run, but at a later, unspecified moment. To keep destruction deterministic, break cycles with [weak references](#weak-references).

### Cycle Collection

The cycle collector runs on the program's own thread, so destructors of collected objects run there too, between two steps of the program. A release that leaves an object with references may have cut the last reference from outside a cycle, so the runtime records the object as a possible root (objects of classes without object fields can't be part of a cycle and are never recorded). A collection looks at what the possible roots reach and frees the objects that only references among themselves keep alive. It runs:

- when enough possible roots have been recorded (currently 10,000);
- when the program calls `System.collectCycles()`;
- once when `main` returns. Cycles that a static field still reaches stay, like every object a static field holds (see [When References Go](#when-references-go)).

For each cycle it frees, every destructor runs before any field is released, so a destructor can still use the other objects of its cycle. The objects are then destroyed as usual: their fields are released, and their memory freed. A destructor that keeps a reference to its object aborts the program, as it does outside a cycle.

```blueprint
class Link {
    public Link next;

    public Link() {
        next = this;           // a Link starts out in a cycle with itself
    }
}

Link a = new Link();
a.next = new Link();
a.next.next = a;               // a -> b -> a
a = new Link();                // the first two links only refer to each other now
System.collectCycles();        // frees them
```

### Destruction Process

When an object's reference count reaches zero, BluePrint follows this destruction sequence:

1. **Execute the object's destructor body** (if defined, and not already run by an [explicit call](#2-explicit-destruction))
2. **Release the references held by its fields** (in reverse declaration order). Each referenced object's count drops, and those that reach zero are destroyed in turn
3. **Deallocate the object's memory**

This ensures proper cleanup order and prevents resource leaks. In a subclass, its destructor runs before its superclass's, and every destructor runs before any field is released: a destructor can use every field, also through a method a subclass overrides. The fields a subclass declares are released before those it inherits.

### When References Go

A reference is held by a variable, a parameter, a field, or an expression whose value is still being used. Each one goes at a fixed point:

- **Variables and parameters** at the end of their scope: the end of their block, or a `return`, `break` or `continue` that leaves it.
- **Fields** when they are assigned another object, and when their object is destroyed. A static field keeps its object until it is assigned again.
- **Static fields** never let go of their object on their own: an object a static field still holds when the program ends is never destroyed, and its destructor doesn't run. Destructors are only guaranteed for objects whose last reference goes while the program runs; anything that must be flushed or closed before the program ends needs an explicit `close()` (see [Try-With-Resources](#try-with-resources-pattern)).
- **Temporaries** as soon as the expression is done with them: `new Buffer(64).size()` destroys the buffer right after the call, and so does a call whose returned object nobody keeps.

### Reference Counting

```blueprint
class Example {
    private Buffer data;

    public Example(Buffer data) {
        this.data = data;  // Buffer's reference count increases
    }
    
    public void demonstrate() {
        Example obj1 = new Example(new Buffer(64)); // Reference count: 1
        Example obj2 = obj1;                    // Reference count: 2
        // At the end of this method obj1 and obj2 go out of scope: reference count 0.
        // The destruction sequence begins immediately:
        // 1. Execute ~Example() destructor body
        // 2. Release data (Buffer's count drops; destroyed if it reaches 0)
        // 3. Deallocate Example object memory
    }
}
```

## Destructors

Destructors provide deterministic cleanup for resources that require explicit management (files, network connections, etc.).

### Destructor Declaration

Destructors are declared in **classes**, using the `~ClassName()` syntax. They take no parameters and return nothing. Blueprints don't specify destructors: a blueprint that needs early cleanup specifies a `close()` method, usually by extending [`AutoCloseable`](#try-with-resources-pattern).

```blueprint
blueprint FileHandler {
    public pure isOpen() {
        output: bool;
    }

    public openFile(filename) {
        input: filename: str;
        output: bool;
        ensures: (openFile == true) ==> isOpen();
    }
    
    public closeFile() {
        output: void;
        ensures: !isOpen();
    }
}
```

### Destructor Implementation

```blueprint
class FileManager : FileHandler {
    private FileStream fileStream;
    private bool open = false;
    
    public FileManager(str filename) {
        // Constructor
        this.fileStream = new FileStream(filename);
    }
    
    public ~FileManager() {
        // Destructor implementation
        if (this.open) {
            this.closeFile();
        }
        this.fileStream.dispose();
        // fileStream itself is released after the destructor body (step 2)
    }

    public bool isOpen() {
        return this.open;
    }
    
    public bool openFile(str filename) {
        this.open = this.fileStream.open(filename);
        return this.open;
    }
    
    public void closeFile() {
        this.fileStream.close();
        this.open = false;
    }
}
```

Rules for destructors:

- A class has at most one destructor. It takes no parameters, returns nothing, and can't be `static` or `final`.
- A destructor may use `this`, but it may not keep a reference to it: storing `this` in a field or static field that outlives the destructor aborts the program when the destructor ends.
- A destructor may not let an exception escape. The compiler rejects a destructor whose [inferred throw set](exceptions.md#checked-exceptions-and-blueprints) isn't empty: catch inside it.
- A subclass destructor runs before its superclass's destructor.
- [Pure](blueprints.md#pure-methods) code may not create objects of a class that has a destructor (or whose superclass has one), because releasing them would run the destructor's side effects.

### Destructor Call Scenarios

#### 1. Automatic Destruction (Garbage Collection)
```blueprint
class AutoCleanup {
    public void demonstrateAutoCleanup() {
        FileManager fm = new FileManager("data.txt");
        fm.openFile("data.txt");
        // When fm goes out of scope and no references remain,
        // the destructor runs immediately
    }
}
```

#### 2. Explicit Destruction
```blueprint
class ExplicitCleanup {
    public void demonstrateExplicitCleanup() {
        FileManager fm = new FileManager("data.txt");
        fm.openFile("data.txt");
        
        try {
            // Use file manager
            processFile(fm);
        } finally {
            fm.~FileManager();  // Explicit destructor call
        }
        // fm.openFile("other.txt");   // BluePrintException: FileManager@0x1a20 was destroyed
    }
}
```

An explicit destructor call releases resources early, while other references to the object may still exist. Its semantics:

- **The object's destructors.** `obj.~Name()` names the destructor of `obj`'s declared class, which must have one (its own or an inherited one) that the caller may access. It runs the destructors of the object's actual class, subclass first, just like automatic destruction: calling `~Shelf()` on a `Cabinet` also runs `~Cabinet()`.
- **Run-once.** The destructor body runs at most once. When the reference count later reaches zero, step 1 of the [destruction process](#destruction-process) is skipped; the fields are released and the memory freed as usual.
- **Destroyed flag.** Every object of a class with a destructor carries a "destroyed" flag. Calling any method on a destroyed object, or calling the destructor a second time, is a **contract violation** (`BluePrintException`). Like other built-in checks, it is removed by `--contracts=off`.
- Only classes that declare a destructor (or inherit one) pay for the flag and the check, and only calls through a reference of such a class are checked. Calls on `this` are not checked, so neither are calls inside the destructors while they run.
- Until contracts arrive (v1.2), the violation aborts the program with an error instead of throwing.

#### 3. RAII Pattern
```blueprint
class RAIIExample {
    public void processFiles(str[] filenames) {
        for (str filename : filenames) {
            // RAII: constructor acquires resource
            FileManager fm = new FileManager(filename);
            
            if (fm.openFile(filename)) {
                // Use the file
                processFile(fm);
            }
            
            // Destructor automatically called when fm goes out of scope
            // This ensures file is always closed, even if exceptions occur
        }
    }
}
```

## Resource Management Patterns

### Try-With-Resources Pattern

`AutoCloseable` is part of `std.core`, so it is available without an import:

```blueprint
// std.core
blueprint AutoCloseable {
    public pure isClosed() {
        output: bool;
    }

    public close() {
        output: void;
        ensures: this.isClosed();
    }
}
```

`try (R r = ...) { ... }` requires `R : AutoCloseable` and calls `r.close()` when the block is left, normally or by an exception. `close()` should be safe to call more than once. The destructor still runs later, when the last reference is gone, so a class usually calls `close()` from its destructor as a safety net:

```blueprint
class DatabaseConnection : AutoCloseable {
    private Connection conn;

    public ~DatabaseConnection() {
        close();
    }

    public void close() {
        if (!conn.isClosed()) {
            conn.close();
        }
    }

    public bool isClosed() {
        return conn.isClosed();
    }
    
    // Usage with automatic cleanup
    public static void queryDatabase(str sql) {
        try (DatabaseConnection db = new DatabaseConnection()) {
            ResultSet results = db.executeQuery(sql);
            processResults(results);
        } // db.close() is called here
    }
}
```

### Weak References

For breaking reference cycles and cache-like scenarios - see [Concurrency](concurrency.md) for thread-safe weak reference patterns:

```blueprint
class Parent {
    private List<Child> children = new ArrayList<Child>();
    
    public void addChild(Child child) {
        children.add(child);
        child.setParent(new WeakReference<Parent>(this));
    }
}

class Child {
    private WeakReference<Parent> parent;
    
    public void setParent(WeakReference<Parent> parent) {
        this.parent = parent;
    }
    
    public Parent? getParent() {
        return parent.get();  // null once the parent has been destroyed
    }
}
```

## Memory Debugging

### Object Lifecycle Tracking

```blueprint
// Compiler flag: --debug-memory
class MemoryDebugExample {
    public void demonstrateTracking() {
        FileManager fm = new FileManager("test.txt");
        // DEBUG: Object FileManager@0x1234 created (refcount 1)

        fm.openFile("test.txt");
        // DEBUG: Resource acquired: file handle for "test.txt"
    }
    // DEBUG: Object FileManager@0x1234 refcount 0, destructor called
    // DEBUG: Resource released: file handle for "test.txt"
}
```

### Cycle Detection

In debug builds the runtime reports objects that were only reclaimed by the cycle collector, because their destructors ran later than the code suggests:

```
WARNING: Cycle reclaimed by cycle collector: Parent@0x2a10 <-> Child@0x2a40
  Destructors ran late. Consider a WeakReference for Child.parent (memory.bp:12)
```

## Best Practices

### 1. Resource Management
- Always implement destructors for classes that manage external resources
- Use RAII pattern for deterministic cleanup
- Prefer try-with-resources for temporary resource usage

### 2. Reference Management
- Avoid circular references; use weak references when needed
- Use local variables when possible to limit object lifetime
- Release long-lived references (for example in caches) explicitly when they are no longer needed

### 3. Performance Considerations

> **Note**: Performance characteristics are conceptual, as the language implementation is not complete yet. Actual memory management performance will be determined during implementation.

- Object pooling for frequently created/destroyed objects
- Lazy initialization for expensive objects
- Avoid creating and dropping many short-lived references in hot loops (each one updates a reference count)

### 4. Destructor Guidelines
- Keep destructors simple and fast
- Don't let exceptions escape destructors (a compile error)
- Don't access other objects that might have been destroyed
- Use destructors only for resource cleanup, not business logic

## Configuration

```blueprint
// Compiler and runtime flags
// --debug-memory            Log object creation and destruction
// --cycle-collector=on|off  Enable the cycle collector (default: on)

class MemoryConfiguration {
    public static void inspect() {
        System.collectCycles();               // Run the cycle collector now
        MemoryStats stats = System.getMemoryUsage();
        DefaultLogger.log("Live objects: " + stats.liveObjects);
    }
}
```

This memory management system provides both automatic convenience and manual control when needed, ensuring both ease of use and deterministic resource cleanup.

> **Memory safety** holds as long as contracts are checked: array bounds, use after an explicit destructor call and null are all guarded by contract checks or by the type system. Reference counting means there is no use-after-free through ordinary references. A build with `--contracts=off` removes the runtime checks, and a program that would have violated one has undefined behaviour (see [Assertion Modes](blueprints.md#assertion-modes)).
