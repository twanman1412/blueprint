# Modules

BluePrint's module system allows you to organize code into reusable components using two import approaches: direct imports from a file and bundle-based imports. An import can name any exported top-level name: a blueprint, a class, or an operation instance (`SubL<i32> for str`).

**Compilation model.** A program is compiled as a whole: all of its source files, its dependencies and the standard library are compiled together. Imports control which names are **visible** in a file, not the order in which files are compiled, so files may import each other in a cycle.

**Dependencies are explicit.** Nothing is linked in implicitly, not even `std.core`. Code that doesn't depend on `std.core` cannot use anything declared there, which includes the primitive types, `str`, `Object` and `Application`. How a file gets `std.core` depends on whether it belongs to a bundle:

- **Files in a bundle.** The compiler looks for a `bundle.manifest` in the file's directory and its parent directories. The first one it finds decides which bundle the file belongs to. That [manifest](#bundle-manifest) lists every bundle the code uses, `std.core` included. Once `std.core` is listed, its names are available in every file of the bundle without an import: almost every bundle depends on it, so repeating the import in every file would add nothing.
- **Standalone files.** A file with no manifest above it belongs to no bundle, so nothing declares its dependencies. It must import `std.core` itself, or import a bundle that depends on `std.core`, which makes `std.core` available in that file too:

```blueprint
// hello.bp: no bundle.manifest in this directory or above it
import bundle std.core;

class HelloWorld : Application {
    public static void main(str[] args) {
        DefaultLogger.log("Hello, World!");
    }
}
```

Without the import, `str`, `Application` and `DefaultLogger` are unknown names, and so is the type of every literal.

Names from every bundle other than `std.core` are always imported in each file that uses them, with the syntax below, whether the file is in a bundle or not.

## Import System

### Direct Blueprint Import

Import specific blueprints directly from their file path:

```blueprint
// Direct import syntax
import file_path.name;

// Examples
import io.FileSystem;           // Import FileSystem blueprint from io directory
import math.Calculator;         // Import Calculator blueprint from math directory
import collections.List;       // Import List blueprint from collections directory

// Using imported blueprints
class MyFileManager : FileSystem {
    public str readFile(str filename) {
        // Implementation here
    }
}

class MyCalculator : Calculator {
    public f64 add(f64 a, f64 b) {
        return a + b;
    }
}
```

### Bundle-Based Import

Import entire bundles or specific blueprints from bundles (similar to Python packages):

```blueprint
// Import entire bundle
import bundle blueprint_bundle_path;

// Import specific names from bundle
import [name1, name2] from bundle blueprint_bundle_path;

// Examples
import bundle std.collections;  // Import everything the collections bundle exports
import bundle network.http;     // Import all HTTP-related names

// Selective imports from bundles: blueprints and classes alike
import [List, ArrayList, Set, Map, HashMap] from bundle std.collections;
import [HttpServer, HttpClient] from bundle network.http;
import [Calculator, MathUtils] from bundle math.advanced;
```

## File Types and Organization

### Blueprint Files (.bpf)

BluePrint supports separate blueprint files (`.bpf`) similar to C++ header files (`.h`). Blueprint files contain only blueprint declarations without implementations:

```blueprint
// math_operations.bpf - Blueprint definitions only
blueprint Calculator {
    public add(a, b) {
        input: a: f64, b: f64;
        output: f64;
        ensures: add == a + b;
    }
    
    public multiply(a, b) {
        input: a: f64, b: f64;
        output: f64;
        ensures: multiply == a * b;
    }
}

blueprint MathUtils {
    public sqrt(x) {
        input: x: f64;
        output: f64;
        requires: x >= 0.0;
        ensures: sqrt * sqrt >= x - 0.001 && sqrt * sqrt <= x + 0.001;
    }
}
```

### Implementation Files (.bp)

Implementation files contain class definitions and can optionally include blueprint declarations:

```blueprint
// math_operations.bp - Implementation file
// Blueprints from math_operations.bpf are automatically available

class BasicCalculator : Calculator {
    public f64 add(f64 a, f64 b) {
        return a + b;
    }
    
    public f64 multiply(f64 a, f64 b) {
        return a * b;
    }
}

class AdvancedMath : MathUtils {
    public f64 sqrt(f64 x) {
        return Math.sqrt(x);   // the std.math class Math
    }
}
```

### Import Resolution with .bpf Files

When importing from a filename, BluePrint checks both `.bp` and `.bpf` files:

```blueprint
// Importing from "math_operations" will check:
// 1. math_operations.bpf
// 2. math_operations.bp
import math_operations.Calculator;

// This import resolves to math_operations.bpf
class MyCalculator : Calculator {
    public f64 add(f64 a, f64 b) {
        return a + b;
    }
}
```

### Automatic Blueprint Access

Implementation files automatically have access to blueprints from matching `.bpf` files:

```
project/
├── utils.bpf          // Blueprint declarations
├── utils.bp           // Implementations (can use blueprints from utils.bpf)
├── main.bp            // Main program
└── tests/
    └── utils_test.bp  // Tests
```

```blueprint
// utils.bpf
export blueprint StringUtils {
    public reverse(text) {
        input: text: str;
        output: str;
        ensures: reverse.length == text.length;
    }
}

// utils.bp - Automatically includes blueprints from utils.bpf
export class StringUtilities : StringUtils {  // StringUtils available without import
    public str reverse(str text) {
        // Implementation
        return reversed;
    }
}

// main.bp - Must explicitly import
import utils.StringUtilities;

class Main : Application {
    public static void main(str[] args) {
        StringUtilities util = new StringUtilities();
        str result = util.reverse("hello");
    }
}
```

### File Organization Best Practices

#### 1. Separate Contracts from Implementation
```
// Recommended structure
mymodule.bpf    // Public blueprint contracts
mymodule.bp     // Implementation classes
```

#### 2. Bundle Organization
```
std/
├── collections/
│   ├── collections.bpf     // Blueprint declarations
│   ├── List.bp             // List implementations
│   ├── Set.bp              // Set implementations
│   └── bundle.manifest
└── io/
    ├── io.bpf              // I/O blueprint declarations
    ├── FileSystem.bp       // File system implementations
    └── bundle.manifest
```

#### 3. Mixed Approach (Optional)
```blueprint
// calculator.bp - Can contain both blueprints and implementations
blueprint Calculator {
    public add(a, b) {
        input: a: f64, b: f64;
        output: f64;
        ensures: add == a + b;
    }
}

class BasicCalculator : Calculator {
    public f64 add(f64 a, f64 b) {
        return a + b;
    }
}
```

## Bundle Structure

Bundles are directory structures containing multiple related blueprints:

```
std/
├── collections/
│   ├── Collections.bpf
│   ├── Set.bp
│   ├── Map.bp
│   └── bundle.manifest
└── math/
    ├── Math.bpf
    ├── Calculator.bp
    ├── MathUtils.bp
    └── bundle.manifest
```

### Bundle Manifest

Each bundle contains a `bundle.manifest` file with its name, version and dependencies. Every bundle the source files use must be listed, `std.core` included. What a bundle exports is decided by the `export` declarations in its source files, not by the manifest:

```manifest
# bundle.manifest for std/collections
bundle: std.collections
version: 1.0.0

dependencies:
  - std.core >= 1.0.0   # required to use str, i32, Object, ... in this bundle
```

A program that is a bundle has a manifest too:

```manifest
# bundle.manifest for a program
bundle: wordcount
version: 0.1.0

dependencies:
  - std.core >= 1.0.0
  - std.collections >= 1.0.0
  - std.io >= 1.0.0
```

### Native Dependencies

Some bundles wrap a system library, for example bindings for LLVM. The compiler cannot assume such a library is installed, so these bundles are never part of the standard library. They declare the library in a `native:` section:

```manifest
# bundle.manifest for the LLVM bindings
bundle: llvm
version: 1.0.0

dependencies:
  - std.core >= 1.0.0

native:
  - llvm >= 18
```

Using such a bundle takes two explicit steps: install the bundle itself (it doesn't ship with the compiler), and install the system library. When the library is missing, the compiler reports which one is needed instead of failing at link time. The standard library bundles have no native dependencies beyond the operating system and the BluePrint runtime.

### Export Declarations

A top-level name (blueprint, class or instance) can only be imported by other files if it is exported. Names that aren't exported are private to their file, except that a `.bp` file sees everything in its matching `.bpf` file. A bundle exports the union of its files' exports. Names can be exported in two ways:

#### 1. Inline Export Declaration
```blueprint
// Export the blueprint directly in its declaration
export blueprint List<T> {
    public add(item) {
        input: item: T;
        output: void;
    }
}
```

#### 2. Export Block
```blueprint
// At the end of a file, export specific blueprints
blueprint List<T> {
    // Blueprint definition
}

blueprint Set<T> {
    // Blueprint definition
}

export { List, Set };
```

#### 3. Exporting Operation Instances
Instances written with `implement ... for` (see [Scoped Instances](operators.md#scoped-instances-implement--for)) are exported and imported like blueprints, named as `Blueprint for Type`:

```blueprint
// text/trim.bp
implement SubL<i32> for str {
    public static str subL(str l, i32 r) { return l.substring(0, l.length - (u32) r); }
}

export { SubL<i32> for str };

// app.bp
import [SubL<i32> for str] from bundle text.trim;

str s = "hello" - 3;   // "he"
```

An instance only applies in files that import it. Importing two instances of the same operation for the same types is a compile error.

Visibility of members is separate from exports: an exported class's members are still `private` unless marked `public` or `protected`, and blueprint methods are always public.

## Usage Examples

### Example 1: File Processing Application

```blueprint
// Import necessary blueprints
import io.FileSystem;
import [List, ArrayList, Set, HashSet] from bundle std.collections;
import text.StringProcessor;

class FileProcessor : FileSystem, StringProcessor {
    public void processFiles(str[] filenames) {
        List<str> results = new ArrayList<str>();
        Set<str> uniqueWords = new HashSet<str>();
        
        for (str filename : filenames) {
            str content = readFile(filename);
            str processed = processText(content);
            results.add(processed);
            
            // Extract unique words
            str[] words = processed.split(" ");
            for (str word : words) {
                uniqueWords.add(word);
            }
        }
        
        DefaultLogger.log("Processed " + results.length() + " files");
        DefaultLogger.log("Found " + uniqueWords.length() + " unique words");
    }
    
    public str readFile(str filename) {
        // Implementation
        return "";
    }
    
    public str processText(str text) {
        // Implementation
        return text.toUpperCase();
    }
}
```

### Example 2: Web Server Application

```blueprint
// Import web-related bundles
import bundle network.http;
import bundle std.collections;
import concurrent.AsyncProcessor;

class WebApplication : HttpServer, AsyncProcessor {
    private Map<str, str> routes;
    
    public WebApplication() {
        this.routes = new HashMap<str, str>();
        setupRoutes();
    }
    
    public async Future<HttpResponse> handleRequest(HttpRequest request) {
        str? response = routes.get(request.getPath());
        if (response != null) {
            return new HttpResponse(200, response);   // response is narrowed to str
        }
        return new HttpResponse(404, "Not Found");
    }
    
    private void setupRoutes() {
        routes.put("/", "Welcome to BluePrint Web Server");
        routes.put("/about", "BluePrint Language Server");
    }
}
```

## Import Resolution Rules

### Search Path

BluePrint searches for modules in the following order:

1. **Current project directory** - Local blueprints and bundles
2. **Project dependencies** - Dependencies specified in project configuration
3. **Standard library** - The `std` bundles shipped with the compiler
4. **Installed bundles** - Bundles installed explicitly, such as bundles with [native dependencies](#native-dependencies)

A bundle found on the search path can only be used if it is listed in the manifest: the search path says where to find a bundle, the manifest says which bundles may be used.

### Namespace Resolution

```blueprint
// When importing from bundles, names are available directly
import [List, ArrayList, Map, HashMap] from bundle std.collections;

class Example {
    public void demonstrateCollections() {
        List<i32> numbers = new ArrayList<i32>();  // Direct usage
        Map<str, i32> mapping = new HashMap<str, i32>();
    }
}

// When importing entire bundles, use bundle prefix if conflicts exist.
// Two imported names only conflict when the name is used unqualified.
import bundle std.collections;
import bundle custom.collections;  // Potential naming conflict

class Example {
    public void demonstrateCollections() {
        // Explicit namespace resolution needed for conflicts
        std.collections.List<i32> standardList = new std.collections.ArrayList<i32>();
        custom.collections.List<i32> customList = new custom.collections.CustomList<i32>();
    }
}
```

### Error Handling

```blueprint
// Import errors are compile-time errors
import nonexistent.Blueprint;  // COMPILE ERROR: Blueprint not found
import [NonExistent] from bundle std.collections;  // COMPILE ERROR: Blueprint not exported

// Circular imports are allowed: if A imports B and B imports A, both see each other's exports
```

> **Note**: Error messages shown in this documentation are not finalized, as the language implementation is not complete yet.

### Version Compatibility

Dependency versions are recorded in the manifest. Resolving version constraints (choosing which version to use) is out of scope until BluePrint has a package manager; until then, the compiler uses the single version it finds on the search path and reports a mismatch as an error.

```manifest
# Bundle dependencies with version constraints
dependencies:
  - std.core >= 1.0.0    # Minimum version 1.0.0
  - math.advanced = 2.1.0 # Exact version 2.1.0
  - network.http >= 1.5.0, < 2.0.0  # Version range
```

Version changes follow semantic versioning:
- **Major version** (x.0.0): Breaking changes to blueprint contracts
- **Minor version** (1.x.0): New blueprints or methods added, backward compatible
- **Patch version** (1.1.x): Implementation fixes, no contract changes

## Standard Library Organization

The BluePrint standard library is organized into logical bundles:

### Core Bundles

- **std/core** - Primitive types (including `str`), Object, Application, Logger, AutoCloseable, Iterable/Iterator/Range, Runnable, Future, the exception hierarchy, and the operation blueprints in `std.core.ops` (its names need no import in a bundle that lists it)
- **std/collections** - Collection, List, Set, Map, Stack, Queue implementations  
- **std/io** - File I/O, streams, readers, writers
- **std/text** - Text processing beyond `str`'s own methods: formatting, regular expressions
- **std/math** - Mathematical operations, random numbers
- **std/concurrent** - Threads, channels, atomics, low-level locks
- **std/network** - HTTP client/server, TCP/UDP sockets
- **std/time** - Date, time, duration utilities

### Import Examples for Standard Library

```blueprint
// Most common imports (std.core needs none: it is listed in the manifest)
import [List, ArrayList, Map] from bundle std.collections;
import [FileSystem] from bundle std.io;
import [HttpServer] from bundle std.network;

// Application using standard library
class StandardApp : Application {
    public static void main(str[] args) {
        List<str> arguments = new ArrayList<str>();
        for (str arg : args) {
            arguments.add(arg);
        }
        
        DefaultLogger.log("Received " + arguments.length() + " arguments");
    }
}
```

This module system provides clear organization while maintaining simplicity and avoiding the complexity of package managers until needed for larger projects.
