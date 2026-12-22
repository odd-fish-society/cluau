---
title: Syntax
section: guide
order: 0
---

# cluau syntax

cluau is **C-syntax-flavoured Luau**: braces and C operators on top of
Luau's types, semantics and standard library. A `.cluau` file is translated
to standard Luau before the Luau type checker and compiler see it. The
translation keeps every line on its own line, so a line number in a Luau
error or a debugger is the line in the `.cluau` file.

Anything not described here is Luau unchanged: the type syntax (`: number`,
`type`, generics, unions, `?`), method calls with `:` (`obj:Method()`),
strings and string interpolation, `#`, `..`, 1-based arrays, `nil`,
`return`, `break`, `continue`, and the compound assignments (`+=`, ...).
An interpolated string's `{}` segments are cluau expressions, translated
like any other (see Operators).

A UTF-8 byte order mark at the start of a file is ignored.

## Statements and blocks

| cluau | Luau |
|---|---|
| `if (c) { ... } else if (d) { ... } else { ... }` | `if c then ... elseif d then ... else ... end` |
| `while (c) { ... }` | `while c do ... end` |
| `for (i = 1, 10) { ... }` | `for i = 1, 10 do ... end` |
| `for (k, v in t) { ... }` | `for k, v in t do ... end` |
| `do { ... } while (c);` | `repeat ... until not (c)` |
| `{ ... }` as a statement | `do ... end` |
| `function f(a: number): number { ... }` | `function f(a: number): number ... end` |
| `let x = 1` | `local x = 1` |
| `const x = 1` | `local x = 1`, and `x` may not be assigned again |

- Conditions are parenthesised: `if (x > 0) { ... }`.
- A `{` opens a block after a statement header (`if (...)`, `while (...)`,
  `for (...)`, `else`, `do`, a function's signature) and at the start of a
  statement. Anywhere else it is a table constructor, as in Luau.
- Luau's call sugar stays: `f "text"` and `f { ... }` are calls. A `{` on
  the same line right after an expression is a table argument. A `{` that
  starts a line after a finished statement is a block; inside parentheses,
  brackets or a table constructor a `{` is always a table.
- A statement ends where its last value or type does: after `x++`, after
  `...`, and after a type such as `let best: string?` or
  `type T = Array<number>`, the next line starts a new statement.
- `local` is accepted as a synonym for `let` (also in `for (local i = 1, n)`).
  A loop's variables may be `const` (`for (const k, v in t)`): the body may
  not assign them.
- Luau's block words (`then`, `end`, `elseif`, `repeat`, `until`) are not
  used; writing one is an error.

## Operators

| cluau | Luau |
|---|---|
| `!=` | `~=` |
| `&&`, `\|\|` | `and`, `or` |
| `!x` | `not x` |
| `a ~/ b`, `a ~/= b` | `a // b`, `a //= b` (floor division) |
| `x++`, `x--` (statements) | `x += 1`, `x -= 1` |
| `a ?? b` | `a` unless it is `nil`, then `b` |
| `x ??= v` (a statement) | `if x == nil then x = v end` |
| `a?.b`, `a?[k]`, `a?:m()` | `nil` when `a` is, otherwise `a.b`, `a[k]`, `a:m()` |

`and`, `or` and `not` are also accepted.

The same holds in an interpolated string's segments, which are ordinary
cluau expressions: `` `{a != b}` ``, `` `{if (n == 1) "one" else "many"}` ``,
a function with a `{ }` body, comments and long strings all work there as
anywhere else. Floor division there is `~/` too, since `//` starts a
comment (which would run to the end of the line, past the string's end).

### Nil: `??` and optional chains

```
let name = user?.profile?.name ?? "anonymous"
let first = list?[1]
logger?:info("started")            // a call only when there is a logger
options.retries ??= 3
```

- `a ?? b` is `a` unless `a` is `nil` (`false` stays `false`); `b` is
  evaluated only when it is needed. `??` binds more loosely than any other
  operator: `a ?? b + 1` is `a ?? (b + 1)`, and `a ?? b ?? c` takes the
  first that is not `nil`.
- `a?.b` is `nil` when `a` is, and `a.b` otherwise; the rest of the chain
  is not read (`a?.b.c` does not index `nil`). `a?[k]` indexes and `a?:m()`
  calls a method the same way. A chain is a value: it cannot be assigned to.
  As a statement, `a?:m()` is a call only when `a` is not `nil`.
- `x ??= v` assigns `v` to `x` only when `x` is `nil` (`x` is a name or a
  field: `options.retries`).
- The types follow: `a ?? b` is `a`'s type without `nil`, or `b`'s, and a
  chain's value is its last step's type, made optional.
- Whatever `a` is, it is evaluated once. A name (or names joined by dots)
  is tested where it is, `(if a ~= nil then a else b)`; any other value
  goes through a small function the translation defines on the file's
  first line. That function's arguments are read in a function of their
  own, so they cannot use `...`.

### If-expressions

An `if` where an expression is expected yields a value:

```
let speed = if (boosted) 2 else 1
let label = if (n == 0) "none" else if (n == 1) "one" else "many"
```

The condition is parenthesised and there are no braces; `else` is
required. It is Luau's if-expression (`if c then a elseif d then b else e`):
only the branch taken is evaluated, and unlike `c && a || b` it works when
`a` is `false` or `nil`. The last branch extends as far as an expression
can, so `if (c) 1 else 2 + x` adds `x` to the `else` branch only. C's
`c ? a : b` is not cluau: `?` and `:` already mean optional types,
annotations and method calls.

## Errors: try, catch, finally, throw

```
function Load(file: string): Config? {
	try {
		return json.decode(fs.read(file)) :: Config
	} catch (error) {
		if (!fs.exists(file)) {
			return nil
		}
		throw error
	} finally {
		print("read", file)
	}
}
```

- `try { }` runs its block; when an error escapes it, `catch (name) { }`
  runs with the error value as `name`. Either `catch` or `finally` may be
  left out, not both.
- The caught value is `unknown` to the type checker (an error can be any
  value); `catch (error: string)` declares it.
- `finally { }` runs after the rest whatever happened: after the block, after
  the catch, and before an error that neither handled travels on.
- A `return`, `break` or `continue` inside `try` or `catch` does what it
  says, from where the statement stands: `return` leaves the function
  (after `finally`), `break` and `continue` act on the loop around the
  statement. A `finally` block cannot return, break or continue.
- `throw value` raises `value` as it is: a re-raised error keeps its
  message and position. It works anywhere, including inside
  `catch (error)`, where the name `error` is the caught value rather than
  Luau's function, and wherever else a local named `error` hides it.
- `try` and `catch` blocks see their function's `...`.
- `try`, `catch`, `finally` and `throw` are keywords only where they start
  those statements; elsewhere they are ordinary names.

It lowers to `pcall`, every line on its line. The file takes Luau's `pcall`
and `table` on its first line, so a local or parameter named `pcall` or
`table` does not change what a `try`, a spread, a pattern's rest or an enum
does.

## Enums

```
enum Color { Red, Green, Blue }
enum Status {
	Ok = 200
	NotFound = 404
}

let c: Color = Color.Red
```

- A member without a value is its own name as a string (`Color.Red ==
  "Red"`): it prints, compares and serialises as itself. A member's value
  may be a string or a number instead.
- The enum's type is the union of its string members (`"Red" | "Green" |
  "Blue"`), so a name that is not a member is a type error; an enum of
  numbers is `number` (Luau has no number literal types), and one with
  both is its strings' union and `number` (`enum M { A = "x", B, C = -1 }`
  is `"x" | "B" | number`).
- The enum is a frozen table: `for (name, value in Status) { }` lists its
  members (`name` is a string, `value` the enum's type), and assigning to
  it is an error, which `cluau check` reports. To the checker its keys are
  the members' names: `Color.Purple` is an error, and so is `Color[s]`
  with a string `s` that may name no member.
- Members are separated by commas or line breaks.

## Parameters with defaults

```
function greet(name: string, greeting: string = "Hello", times = 1): string {
	return string.rep(`{greeting}, {name}! `, times)
}

greet("Ann")             // "Hello, Ann! "
greet("Bo", "Hi", 2)
greet("Cy", nil, 3)      // nil takes the default too
```

- A parameter with a default may be left out, or given `nil`, and takes
  its default. The default is evaluated at each call that needs it, and
  may use the parameters before it (`function span(a: number, b = a + 10)`).
- To its callers the parameter is optional (`greeting: string?`); in the
  body it has its type (`string`). An unannotated parameter whose default
  is a number, string or boolean has that type; any other has its
  default's type (`b = a + 10`: `number`), though strict typing asks for
  its annotation.
- A default is written on the parameter's line. Methods take defaults too.

## Destructuring

```
const { name, age } = person              // local name, age = person.name, person.age
let [first, second] = splitPair(text)     // its first two items
const { name: who, pos: { x, y } } = e     // renamed, and nested
const { port = 8080, host = "localhost" } = options
const [head, ...tail] = list              // tail: the items after the first
```

- `{ a, b }` takes fields by their names, `[a, b]` takes items in order;
  each name becomes a local (`const` ones may not be assigned again).
- `field: name` takes a field into a local of another name, and
  `field: { ... }` or `field: [ ... ]` takes it apart in turn; a list's
  items nest the same way, `[[a, b], c]` (in a pattern, `[[` is two
  brackets, not the start of a long string).
- `name = value` gives a default for a field or item that is nil. The
  default is evaluated only then, and may use the names before it in the
  pattern (`[a, b = a]`).
- `...name`, a list pattern's last, is a new list of the items after
  those before it. A table's other fields are not gathered this way.
- The value is evaluated once.
- A loop takes its variables apart the same way: `for (_, { name, size }
  in ipairs(files))` or `for (_, [key, value] in ipairs(pairs))`.

## Rest parameters and spreads

```
function sum(...numbers: number): number {   // numbers: { number }
	let total = 0
	for (_, n in numbers) {
		total += n
	}
	return total
}

const list = { 1, 2, 3 }
sum(...list)                                 // sum(1, 2, 3)
const longer = { 0, ...list, 4 }             // { 0, 1, 2, 3, 4 }
const settings = { ...defaults, port = 8080 } // defaults' fields, port replaced
```

- `...name: T`, a function's last parameter, is a list of the arguments
  from there on (`{ T }`, empty when there are none). Luau's own `...` is
  still there for passing them on.
- `...items` as a call's last argument passes the list's items as the
  arguments. It goes last, since only a call's last argument can be several
  values.
- In a table, `...items` adds the list's items where it stands and copies
  the table's other fields; later fields replace earlier ones. The new
  table is typed as all of its parts together, so spreading lists of
  different item types needs an annotation. Spreading anything other than a
  table is an error.

## Async functions and await

```
const http = require("@std/http")

async function size(url: string): number {
	return #http.get(url).body
}

const a = size("https://example.com")       // started now, running side by side
const b = size("https://example.org")
print(await a + await b)
```

- In scripts, an `async function` runs as an `@std/task` task: calling it
  starts the task and returns it at once, and the task runs until it first
  waits. Its declared type is what the task gives back: `async function
  f(): string` returns a `Task<string>`.
- `await task` waits for the task to finish and gives back what it
  returned. In a task the others run meanwhile; in the script's own code,
  the tasks run until it is done. `await` works anywhere in a script, not
  only in async functions.
- An error in an async function's task is raised where the task is
  awaited, so a `try` around the `await` catches it, with the task's stack
  in the report. One that nothing awaits is raised once the script's own
  code has finished.
- `await` binds like a unary operator: `await load(url).body` waits for
  `load(url).body`, and `(await load(url)).body` for the call. In a script,
  `await` followed by a value on its line is the keyword, so a function
  named `await` is called as a member (`task.await(t)`) or renamed.
- Methods can be async (`async function Load(path: string): string` in a
  class); a generator cannot.

## Explicit type arguments

A generic function's type arguments are inferred from its arguments.
Where they cannot be (or to state them), Luau's `f<<T>>(...)` gives them,
and cluau passes it through:

```
function first<T>(items: { T }): T? {
	return items[1]
}

const name = first<<string>>({})   // string? (from `{}` alone, T is unknown)
```

## Switch

```
switch (command) {
	case "start", "run":
		start()
	case "stop": stop()
	default:
		print(`unknown command {command}`)
}
```

- The value is evaluated once and compared with each case's values in
  turn, with `==`; the first case that matches runs, and only it. When none
  matches, `default` runs (if there is one: it is the last clause).
- A case's values are expressions, separated by commas and ended by a
  colon; a method call in one is parenthesised (`case (item:kind()):`).
- A case ends where the next begins: there is no fall-through, and a
  `break` in a case is an error (it could only leave the loop around the
  switch). `continue` goes on with the loop around it.
- When the value is a name, the cases narrow its type, as an `if` on
  `==` does, up to the first case whose values run code (a call, an
  operator), which could change what the name holds: from there on the
  cases compare the value the switch read.

## Generators

```
function* countdown(from: number): number {
	for (i = from, 1, -1) {
		yield i
	}
}

for (n in countdown(3)) {
	print(n)          // 3, 2, 1
}
```

- A `function*` is a generator: calling it returns an iterator, and its
  body runs only as a loop asks for values, up to each `yield`. `yield a,
  b` gives several values; `return` (without a value) ends it, and so does
  reaching the end of its body.
- The generator's declared type is what it yields: `function* f(): number`
  is a function returning `() -> number?`, an iterator whose value is
  `nil` once it is done, and every `yield` is checked against it.
  `function* f(): (string, number)` yields pairs.
- The iterator can also be called directly: `local next = countdown(2)`,
  then `next()` is `2`, `1`, then `nil`, and `nil` again on every call
  after.
- `yield` is a keyword only in a generator's body (not in a function
  inside it); elsewhere it is a name. A generator is a coroutine: what it
  yields goes to its loop even from inside a `try`, a `switch` or a loop.

## Comments

| cluau | Luau |
|---|---|
| `// line` | `-- line` |
| `/* block */` | `--[[ block ]]` |

`--` is the decrement operator, never a comment.

A `//!` comment before the file's code would be a Luau mode comment
(`--!nonstrict`): it is an error, since the host decides the checking mode.
Anywhere else `//!` is an ordinary comment.

## Classes

A file may declare one class. It must be the file's last statement; the
file's module value is the class. (A script that `cluau` runs may declare
any number, anywhere at its top level, and construct them by calling them:
see [scripting.md](scripting.md#classes-in-scripts).)

```
class Player {
	@export Speed: number = 4        // a property the host exposes (an inspector field)
	VelocityY: number = 0            // a declared field
	GroundY: number = 0

	function OnStart() {
		self.GroundY = self.Entity.Transform.Position.y
	}

	function OnFixedUpdate(dt: number) {
		if (self:Grounded()) {
			self.VelocityY = 0
		}
	}

	function Grounded(): boolean {
		return self.Entity.Transform.Position.y <= self.GroundY
	}
}
```

- A field is `Name: Type [= default]`, one per line. Attributes before it
  (`@export`, `@range(0, 50)`, ...) are passed to the host's class profile,
  with the text of their arguments. The default is
  translated like any other expression (a `function (...) { ... }` value
  included) and may continue on the next lines while a bracket is open.
  In a script, and for a host whose profile keeps cluau's lowering of
  fields, the default is checked against the field's type.
- A method is a `function` in the class body. Its `self` is the class type,
  added for you.
- The class type has exactly the declared fields and methods (plus the
  host's base members): using an undeclared field is a type error.
- What `@export` means, and which base members `self` has, depend on the
  host that runs the script (its *class profile*). TinyEngine's profile
  makes `@export` fields inspector properties and gives `self` an `Entity`.
- `static Name = expression` is a member of the module table, not of an
  instance (the class's own `Name`, shared by every instance). It is how a
  class carries tables a host reads from the module, e.g. TinyEngine's
  `static Server = { Reset = ... }`.
  A static's expression is translated like any other (braces, operators);
  a `function (...) { ... }` value inside it is an ordinary function.
- `signal Name(param: Type, ...)` declares a signal the class emits, with
  its payload's types (every parameter typed). The names become the module
  table's signal list (`Class.Signals = { "Name", ... }`, the member the
  host's profile names); a host uses the declarations to type its emit and
  connect calls - TinyEngine types every `Emit`, `On` and `Multicast` in
  the workspace from them, so an undeclared name or a wrong payload is a
  type error. A class with signal declarations has no `static Signals`.

  ```
  class Coin {
  	signal Collected(position: vec3)

  	function OnStart() {
  		World.Emit("Collected", self.Entity.Transform.Position)
  	}
  }
  ```
- A host may spell a field's type differently in Luau (its profile's
  `FieldType`): TinyEngine's `AssetRef<Scene>` field is a `string` (the
  asset's path) to the type checker, and an asset picker in the inspector.
- A host whose instances carry their signals as objects sets its profile's
  `SignalType`, and each declared signal becomes a member of the class type
  (TinyEngine: `Collected: Signal<vec3>`, so `self.Collected:Emit(...)`
  checks against the declaration).

## Value files

A value file holds values and nothing else, for data a person writes and a
program reads:

```
/// The engine small ships use.
return ShipPart {
	Name = "Light engine",
	Mass = 1_200, // kg
	Engine = { Thrust = 40000, FuelBurn = 2.5 },
	Tags = { "small", "loud" },
}
```

- It is one `return` of a table, after the name of its type if it has one.
- A value is a number, text, `true`, `false` or a table. A table holds named
  values or a list, not both. A name that is not a plain word is written
  `["a name"]`.
- It is parsed, never run. A variable, a call or a calculation in it is an
  error, so a value file from someone else can do nothing.
- To an editor and to `cluau fmt` it is a cluau file like any other.

`cluau/data.h` reads and writes them for a program that embeds cluau:
`Parse` gives the values with their places, `Write` a new file's text, and
`Update` a file's text with only what changed replaced, so comments, blank
lines and numbers stay as they were typed.

## Strict typing

Hosts may enforce cluau's strict rules (`cluau_check`):

1. Every module is checked in Luau's strict mode.
2. `any` is an error wherever it appears in an annotation or a cast, or
   flows into a value the script uses, unless that line carries an
   exemption comment: `// allow-any: <reason>` (the reason is required).
3. Function parameters are annotated unless their type comes from
   context (a callback's comes from the parameter it is passed to, a
   function's assigned to a local or a typed field from its type); a type
   Luau infers from what the body does with a parameter is not context. A
   function that returns a value annotates its return type: a declared
   one, one assigned to a `const` or `let` or later to a local or member
   without a declared type (`T.Make = function ...`, `static Make =
   function ...`), and a function expression with no type from context.
4. `self` has only the declared fields.
5. A `const` local is never assigned again.

An exemption that covers nothing is a warning.

## Manifest mode

A host may translate in *manifest mode* (Kiln's build manifests):
`function`, `while`, `do { } while`, `try` and `class` are rejected, and
the file is declarations only.

## Converting

`cluau convert [--verify] <file.luau>` rewrites standard Luau as cluau,
keeping every line on its line: block words become braces, conditions get
parentheses, `local` becomes `let`, the operators and comments take their
cluau spelling (`--` comments become `//`, `--[[ ]]` becomes `/* */`).
`repeat ... until c` becomes `do { ... } while (!(c));`, however many
lines the condition takes. It does not restructure code: a module table
stays a module table. Luau's `const x = 1` and `const function f()` stay
as they are (cluau's `const` is the same). A byte order mark is kept.

Mode comments before the code (`--!strict`, `--!native`, `--!optimize 2`,
...) are dropped: cluau hosts decide the mode. cluau accepts no `//!` at
the start of a line, so any other `--!` comment there becomes `// !`.

An if-expression becomes cluau's (`if a then b elseif c then d else e`
-> `if (a) b else if (c) d else e`), in an interpolated string's `{}`
segments too. A comment inside a segment is dropped (with a warning). A
call whose table argument starts the next line (`f` then `{ x = 1 }`)
gets its parentheses (`f(` then `{ x = 1 })`), since in cluau that `{`
would open a block; for the same reason a do-block after a value or a
type on its line (`local x: number? do`) is written `; {`.

What has no cluau form is reported as an error and left as written: an
identifier that is a cluau keyword (`let`, `class`, and `const` other than
Luau's declaration); `if local` and `while local`; a function, or a long
string holding braces, quotes or backticks, inside an interpolated
string's segment; and a call to a function named `throw` or `try` where
cluau reads a statement's start (at the start of a line, or after `;` or
a block's brace: `throw(x)` there would read as cluau's `throw`).

`--verify` translates the result back and checks it is the input's tokens
again, each on its line (comments, parentheses, `;` and doubled `not`s
aside; an if-expression's `then` may move to the condition's line). The
`cluau` tool then parses the input and the round trip with Luau's parser
and checks they are the same program (parentheses and doubled `not`s
aside), so a passing `--verify` means the result translates back to Luau
that parses to the input's program. Input that Luau does not parse fails
it. A host that embeds only the translator gets the token check
(`VerifyConversion`), which cannot see brackets in the wrong place.

