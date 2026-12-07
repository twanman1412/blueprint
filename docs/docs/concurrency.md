# Concurrency

BluePrint's concurrency is built around **async/await**: async methods run as lightweight tasks on a runtime thread pool. OS threads, channels, synchronized methods and atomics complete the picture, and all of them work with blueprint contracts.

## Overview

1. **Async/await**: the primary model. Calling an async method starts a task immediately and returns a `Future<T>`; `await` suspends the caller until it completes.
2. **Channels**: library types (`std.concurrent`) for passing messages between tasks. Their `send` and `receive` methods are async.
3. **OS threads**: the `Thread` class runs a `Runnable` on its own operating-system thread, for long-running or blocking work.
4. **Synchronized methods**: a `synchronized` blueprint method promises that calls are atomic with respect to the object's other synchronized methods. A `synchronized` class method fulfils that promise by taking the object's lock automatically.
5. **Atomics and `volatile`**: for lock-free code and simple flags.

## Async and Await

```blueprint
blueprint WeatherService {
    public async temperature(city) {
        input: city: str;
        output: Future<f64>;
        requires: city != "";
    }
}

class Weather : WeatherService {
    public async Future<f64> temperature(str city) {
        str json = await Http.getAsync("https://weather.example/" + city);
        return Json.parse(json).getF64("temp");
    }

    public async Future<f64> average(str[] cities) {
        List<Future<f64>> pending = new ArrayList<Future<f64>>();
        for (str city : cities) {
            pending.add(temperature(city));     // each task starts here, in parallel
        }
        f64[] temps = await Future.all(pending);
        return Stats.mean(temps);
    }
}
```

The rules:

- **Eager start.** Calling an async method schedules its body on the runtime's work-stealing thread pool immediately, and returns a `Future<T>`. The task runs whether or not anyone awaits it.
- **`await f`** suspends the current task, without blocking its OS thread, until `f` completes. It then evaluates to the result, or rethrows the exception the task ended with. `await` is only allowed inside async methods. Synchronous code can block on a future with `f.get()`.
- **Parallelism.** The pool has one worker per CPU core by default, so tasks really do run in parallel. Data shared between tasks needs the same protection as data shared between threads (`synchronized`, atomics, or channels).
- **No blocking in tasks.** A blocking call (`Thread.sleep`, synchronous I/O, waiting on a `Mutex`) inside a task blocks its worker thread. Use the async versions (`await Future.delay(ms)`, `Http.getAsync`, ...) instead.
- **`async void`** methods are fire-and-forget: they return nothing that can be awaited. An exception that escapes one, or that ends a future nobody awaits, is passed to the runtime's unhandled-error handler, which prints it by default.
- **Contracts.** `requires` is checked when the method is called. `ensures` is checked against the completed value when the task finishes; a violation fails the future (see [Async Methods](functions.md#async-methods)).

Cancellation and timeouts on arbitrary futures are not part of the current design; libraries offer timeouts on their own async operations (`Http.getAsync(url, timeoutMs)`).

## Channels

Channels pass values between tasks. They are ordinary library types:

```blueprint
// std.concurrent
blueprint Channel<T> {
    public async send(item) {
        input: item: T;
        output: Future<void>;
        throws: ChannelClosedException;     // the channel can close at any moment: not a precondition
    }

    public async receive() {
        output: Future<T?>;                 // null once the channel is closed and drained
    }

    public trySend(item) {
        input: item: T;
        output: bool;                       // false if full or closed; never waits
    }

    public tryReceive() {
        output: T?;                         // null if nothing is available; never waits
    }

    public close() {
        output: void;
        ensures: isClosed();
    }

    public synchronized pure isClosed() {
        output: bool;
    }
}
```

`BufferedChannel<T>(capacity)` suspends senders while its buffer is full and receivers while it is empty. `UnbufferedChannel<T>` hands each value directly from a sender to a receiver. Both are implemented with async-aware locks, so a waiting task never blocks a worker thread.

```blueprint
class Summer {
    public async Future<i64> sumAll(i32[] numbers) {
        Channel<i32> channel = new BufferedChannel<i32>(16);
        Future<void> producer = produce(channel, numbers);    // starts now

        i64 total = 0;
        i32? n = await channel.receive();
        while (n != null) {
            total += n;                     // n is narrowed to i32 here
            n = await channel.receive();
        }
        await producer;                     // rethrows if the producer failed
        return total;
    }

    private async Future<void> produce(Channel<i32> channel, i32[] numbers) {
        for (i32 n : numbers) {
            await channel.send(n);          // suspends while the buffer is full
        }
        channel.close();
    }
}
```

## OS Threads

For work that blocks or runs for a long time, start a dedicated OS thread. A thread runs a `Runnable`:

```blueprint
// std.core
blueprint Runnable {
    public run() {
        output: void;
    }
}

// std.concurrent (excerpt)
class Thread {
    public Thread(Runnable task) { ... }
    public void start() { ... }
    public void join() { ... }                     // blocks until run() returns
    public static void sleep(u32 millis) { ... }   // blocks the current OS thread
}
```

```blueprint
blueprint ThreadSafeCounter {
    invariant: get() >= 0;

    public synchronized increment() {
        output: void;
        ensures: get() == old(get()) + 1;
    }

    public synchronized decrement() {
        output: void;
        requires: get() > 0;
        ensures: get() == old(get()) - 1;
    }

    public synchronized pure get() {
        output: i32;
    }
}

class Counter : ThreadSafeCounter {
    private i32 count = 0;

    // synchronized takes the object's lock: no manual mutex needed
    public synchronized void increment() {
        this.count++;
    }

    public synchronized void decrement() {
        this.count--;          // requires: get() > 0 is checked inside the lock, before the body
    }

    public synchronized i32 get() {
        return this.count;
    }
}

class Worker : Runnable {
    private Counter counter;

    public Worker(Counter counter) { this.counter = counter; }

    public void run() {
        for (u32 i : 0..1000) {
            counter.increment();
        }
    }
}

class Main : Application {
    public static void main(str[] args) {
        Counter counter = new Counter();
        Thread a = new Thread(new Worker(counter));
        Thread b = new Thread(new Worker(counter));
        a.start();
        b.start();
        a.join();
        b.join();
        DefaultLogger.log(counter.get());   // 2000
    }
}
```

## Thread Safety and Synchronized Methods

`synchronized` means something slightly different in a blueprint and in a class:

- **In a blueprint**, it is a **contract**: concurrent calls to the object's synchronized methods behave as if they ran one at a time (they are atomic and linearizable). Their pre- and postconditions hold for each call as if no other thread were running.
- **In a class**, it is an **implementation**: the method takes the object's lock for its whole body. The lock is reentrant, so a synchronized method can call another synchronized method on `this`.

The **contract checks of a synchronized method run inside the lock**: `requires` is checked after the lock is taken, and `ensures` and invariants before it is released. That is what makes a precondition like `requires: get() > 0` meaningful under concurrency: no other thread can change the state between the check and the body.

A class can fulfil a synchronized contract either with `synchronized` methods or with its own lock-free technique. The compiler checks that each synchronized blueprint method is implemented by a `synchronized` method, or by a method marked `lockfree`. `lockfree` is the implementer's statement that the method is atomic without a lock; the compiler can't check it. The contract checks of a `lockfree` method run without a lock, so they may observe concurrent changes.

### Synchronized Blueprint Contracts

```blueprint
blueprint BankAccount {
    invariant: getBalance() >= 0;

    public synchronized deposit(amount) {
        input: amount: fr64;
        output: void;
        requires: amount > 0;
        ensures: getBalance() == old(getBalance()) + amount;
    }

    public synchronized withdraw(amount) {
        input: amount: fr64;
        output: bool;
        requires: amount > 0;
        ensures: withdraw ==> (getBalance() == old(getBalance()) - amount);
        ensures: !withdraw ==> (getBalance() == old(getBalance()));
    }

    public synchronized pure getBalance() {
        output: fr64;
    }
}

blueprint ConcurrentCache<K : Hashable, V> {
    public synchronized put(key, value) {
        input: key: K, value: V;
        output: V?;
        ensures: this.get(key) == value;
    }

    public synchronized pure get(key) {
        input: key: K;
        output: V?;
    }

    public synchronized pure isEmpty() {
        output: bool;
    }

    public synchronized clear() {
        output: void;
        ensures: this.isEmpty();
    }
}
```

### Synchronized Method Implementations

```blueprint
class ThreadSafeBankAccount : BankAccount {
    private fr64 balance = 0;

    public synchronized void deposit(fr64 amount) {
        this.balance += amount;
        this.notifyBalanceChange();
    }

    public synchronized bool withdraw(fr64 amount) {
        if (this.balance >= amount) {
            this.balance -= amount;
            this.notifyBalanceChange();
            return true;
        }
        return false;
    }

    public synchronized fr64 getBalance() {
        return this.balance;
    }

    private void notifyBalanceChange() {
        // Called while the lock is held
        DefaultLogger.log("Balance changed to: " + this.balance);
    }
}

// The blueprint asks for atomicity, not for a lock:
// a lock-free implementation can satisfy the same contract
class LockFreeConcurrentCache<K : Hashable, V> : ConcurrentCache<K, V> {
    private AtomicReference<Node<K, V>?[]> table = new AtomicReference<Node<K, V>?[]>(new Node<K, V>?[16]);
    private AtomicInteger size = new AtomicInteger(0);

    public lockfree V? put(K key, V value) { ... }
    public lockfree V? get(K key) { ... }
    public lockfree bool isEmpty() { return size.get() == 0; }

    public lockfree void clear() {
        table.set(new Node<K, V>?[16]);   // single atomic swap
        size.set(0);
    }
}
```

## Atomics

```blueprint
// std.concurrent
// No ensures clauses: another thread may change the value right after the
// operation, so a postcondition about get() could fail even though the
// operation itself was correct.
blueprint AtomicOperations<T> {
    public pure get() {
        output: T;
    }

    public set(newValue) {
        input: newValue: T;
        output: void;
    }

    public compareAndSwap(expected, newValue) {    // true if the value was expected and is now newValue
        input:
            expected: T,
            newValue: T;
        output: bool;
    }

    public getAndSet(newValue) {                   // returns the previous value
        input: newValue: T;
        output: T;
    }
}

// Each method compiles to a single atomic CPU instruction
class AtomicInteger : AtomicOperations<i32> { ... }
class AtomicReference<T> : AtomicOperations<T> { ... }

AtomicInteger counter = new AtomicInteger(0);
if (counter.compareAndSwap(0, 1)) {
    DefaultLogger.log("First!");
}
```

The same caution applies to your own contracts on shared state: a postcondition about state that other threads can change only holds reliably inside a `synchronized` method, whose checks run while the lock is held.

### `volatile`

A `volatile` field is read and written atomically, and every write is immediately visible to all threads. It is allowed for `bool`, numeric types of at most 64 bits, `char`, and references. Use it for simple flags; anything that combines a read with a write needs `synchronized` or an atomic:

```blueprint
class Server {
    private volatile bool running = true;

    public async void serve() {
        while (running) {
            HttpRequest request = await Network.acceptAsync();
            respond(request);               // async void: runs concurrently
        }
    }

    public void stop() {
        running = false;                    // seen by serve() on its next check
    }

    private async void respond(HttpRequest request) { ... }
}
```

## Complete Example: Batch Requests

```blueprint
blueprint WebServerHandler {
    public async handleRequest(request) {
        input: request: HttpRequest;
        output: Future<HttpResponse>;
    }

    public async processRequestBatch(requests) {
        input: requests: HttpRequest[];
        output: Future<HttpResponse[]>;
        ensures: processRequestBatch.length == requests.length;   // checked on the completed array
    }
}

class AsyncWebServer : WebServerHandler {
    public async Future<HttpResponse> handleRequest(HttpRequest request) {
        try {
            str data = await DatabaseService.queryAsync(request.getQuery());
            return HttpResponse.ok(data);
        } catch (DatabaseException e) {
            return HttpResponse.error(500, e.getMessage());
        }
    }

    public async Future<HttpResponse[]> processRequestBatch(HttpRequest[] requests) {
        List<Future<HttpResponse>> handlers = new ArrayList<Future<HttpResponse>>();
        for (HttpRequest request : requests) {
            handlers.add(handleRequest(request));    // all start immediately
        }
        return await Future.all(handlers);           // results in request order
    }
}
```

## Async/Await with Error Handling

```blueprint
blueprint AsyncDatabase {
    public async query(sql) {
        input: sql: str;
        output: Future<ResultSet>;
        throws: SQLException, TimeoutException;
        requires: !sql.isEmpty();
    }
}

class DatabaseTimeoutException : TimeoutException { ... }

class DatabaseConnection : AsyncDatabase {
    public async Future<ResultSet> query(str sql) {
        try {
            Connection conn = await connectionPool.getConnection();
            try {
                PreparedStatement stmt = conn.prepareStatement(sql);
                return await stmt.executeQuery();
            } finally {
                connectionPool.releaseConnection(conn);
            }
        } catch (TimeoutException e) {
            // allowed: DatabaseTimeoutException is a TimeoutException
            throw new DatabaseTimeoutException("Query timed out: " + sql, e);
        }
    }

    public async void processQueries() {
        str[] queries = {"SELECT * FROM users", "SELECT * FROM orders"};

        // Parallel execution
        List<Future<ResultSet>> futures = new ArrayList<Future<ResultSet>>();
        for (str q : queries) {
            futures.add(query(q));
        }

        // Collect results
        for (u32 i : 0..queries.length) {
            try {
                ResultSet results = await futures.get(i);
                processResults(results);
            } catch (SQLException e) {
                DefaultLogger.error("Query failed: " + queries[i] + " - " + e.getMessage());
            }
        }
    }
}
```

## Best Practices

### 1. Choosing a Model
- **Async/await**: the default, for I/O-bound work and for parallel CPU work split into tasks
- **Channels**: for pipelines and producer/consumer setups between tasks
- **OS threads** (`Thread`): for work that must block (legacy synchronous APIs) or runs for the program's lifetime

### 2. Synchronization in Blueprints
- Mark methods `synchronized` in the blueprint when callers rely on atomicity; that is part of the contract
- Implement them with `synchronized` methods, unless you have a proven lock-free design (`lockfree`)
- Don't combine `synchronized` with a manual mutex on the same object: the method already holds the lock
- Write preconditions that another thread could invalidate as exceptions (`throws`), not `requires`, unless the method is synchronized
- Use `volatile` only for single-word flags that are read without a lock

### 3. Channels
- Close a channel when the producer is done, so receivers see `null` and stop
- Await producer tasks after draining a channel, so their exceptions aren't lost
- Use `trySend`/`tryReceive` only where waiting is not an option

> **Note**: Performance characteristics of the concurrency runtime are conceptual, as the language implementation is not complete yet.
