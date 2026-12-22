#pragma once

// cluau - C-syntax-flavoured Luau. Translate() turns a .cluau source into
// standard Luau text. Every output line is the same line of the input (only
// columns move), and the SourceMap converts positions both ways. The
// translator has no dependencies and knows nothing about any host: what a
// class's attributes mean and which members `self` starts with come from
// the host's ClassProfile.
//
// Lines and columns are 0-based; columns count bytes.

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cluau {

	struct Position
	{
		int Line = 0;
		int Col = 0;
		bool operator==(const Position& other) const { return Line == other.Line && Col == other.Col; }
		bool operator<(const Position& other) const { return Line != other.Line ? Line < other.Line : Col < other.Col; }
	};

	struct Range
	{
		Position Begin;
		Position End;
	};

	struct Diagnostic
	{
		Range At;
		std::string Message;
		bool Warning = false;
	};

	// Column anchors per line: a pair (source column, Luau column) at every
	// token boundary the translation touched. Between anchors the text is
	// copied byte for byte.
	class SourceMap
	{
	public:
		// A source position in the Luau text (the same line).
		Position ToLuau(Position source) const;
		// A Luau position in the source (the same line). A position inside
		// text the translator generated maps to the start of what it stands
		// for.
		Position FromLuau(Position luau) const;

		void AddAnchor(int line, int sourceCol, int luauCol);

		// Source text the translation moved along its line (a parameter's
		// default, evaluated where the function's body starts), with
		// anchors of its own (source column, Luau column) that take
		// positions in it to where it is and back.
		struct Segment
		{
			int Line = 0;
			int SourceBegin = 0, SourceEnd = 0; // its columns in the source
			int LuauBegin = 0, LuauEnd = 0;     // and in the Luau
			std::vector<std::pair<int, int>> Anchors;
		};
		void AddSegment(Segment segment);

	private:
		struct Anchor
		{
			int Source = 0;
			int Luau = 0;
		};
		std::map<int, std::vector<Anchor>> m_Lines;
		std::map<int, std::vector<Segment>> m_Segments;
	};

	// An `// allow-any: <reason>` comment (the strict rules' line exemption).
	struct Exemption
	{
		int Line = 0;
		std::string Reason;
	};

	// `@name` or `@name(arguments)` before a class's field.
	struct ClassAttribute
	{
		std::string Name;      // without '@'
		std::string Arguments; // the text between the parentheses ("" without any); data::ParseValue reads values
		Range At;              // the name
		// It has this name.
		bool operator==(std::string_view name) const { return Name == name; }
	};

	struct ClassField
	{
		std::string Name;
		std::string Type;      // the annotation's text ("" when absent)
		std::string Default;   // the default expression's text, translated, its line breaks kept ("" when absent)
		std::vector<ClassAttribute> Attributes; // "export", "replicated", ...
		Range At;              // the field's name
	};

	struct ClassMethod
	{
		std::string Name;
		std::string Generics;   // `function Name<T>(...)`: "<T>" ("" when absent)
		std::string Params;     // the parameter list's text, translated, without the parentheses
		std::string ReturnType; // "" when absent
		bool ReturnsValue = false; // the body has a `return <expression>`
		bool Abstract = false;     // `abstract function Name(...): Type`: no body, a subclass defines it
		Range At;               // the method's name
		int BodyBeginLine = 0;
		int BodyEndLine = 0;
	};

	// `signal Name(param: Type, ...)` in a class body: a signal the class
	// emits, with its payload's types. A host types its
	// emit / connect calls from these; the module table lists the names.
	struct ClassSignal
	{
		std::string Name;
		std::string Params; // the parameter list's text, without the parentheses
		Range At;           // the signal's name
	};

	struct ClassInfo
	{
		std::string Name;
		Range At;            // the class's name
		std::string Base;    // `class Name extends Base`: the base class's expression ("" without one)
		Range BaseAt;        // the base's expression
		bool Abstract = false; // `abstract class`: not constructed itself, only its subclasses
		// The class declares no Init and inherits one from a base the
		// translator cannot see (another module's): its constructor's
		// arguments cannot be typed.
		bool UncheckedConstructor = false;
		int BodyBeginLine = 0;
		int BodyEndLine = 0; // the closing brace's line
		std::vector<ClassField> Fields;
		std::vector<ClassMethod> Methods;
		std::vector<std::string> Statics; // `static Name = value` members (of the module table)
		std::vector<ClassSignal> Signals;
	};

	// A class's members as Luau types, for a profile's Header hook.
	struct ClassMembers
	{
		// The instance members that are not methods ("X: number, Y: number, ":
		// the profile's base members, the fields, signal members).
		std::string Fields;
		struct Method
		{
			std::string Name;
			std::string ParamTypes; // after `self`: ", x: number, y: number" ("" without parameters)
			std::string ReturnType; // "()" when it returns nothing
			std::string Generics;   // "<T>" for a generic method ("" otherwise), before the function type's `(`
		};
		std::vector<Method> Methods;
		// The constructor's parameter types (", x: number", "" for none):
		// the class's Init, or the one it inherits from a base declared
		// earlier in the file. Empty when the Init comes from a base the
		// translator cannot see (another module's class).
		std::optional<std::string> CtorParams;
		std::string CtorGenerics; // the constructor's generic parameters ("<T>"; "" when it has none)
	};

	// The class line a Header hook writes: `local $Class = <TableInit>; <Types>`.
	struct ClassHeader
	{
		std::string TableInit;
		std::string Types; // type declarations (at least `export type $Class = ...`)
	};

	// What a class lowers to beyond cluau's generic shape (a module table, a
	// type, methods). Every string may use "$Class" for the class's name.
	struct ClassProfile
	{
		// Emitted right after `local $Class = ` on the class line.
		std::string TableInit = "{ Fields = {} }";
		// Members every instance has before its own fields (each ends with
		// ", "), e.g. "Entity: Entity, ".
		std::string BaseMembers;
		// The statement a field lowers to (on the field's line). Arguments:
		// the field and the class name. Returning "" drops the field from
		// the module table (it is still part of the type). The default
		// lowering is "$Class.Fields.<Name> = <Default>", the Default passed
		// through a function taking the field's type (so that the checker
		// checks it against the type). A lowering that
		// contains the Default as it is keeps the default's own tokens in
		// place (so a default spanning lines keeps them); one that does not
		// must fit on the field's line.
		std::function<std::string(const ClassField&, const std::string& className, std::string& error)> LowerField;
		// A field's Luau type in the class type (null = its declared type),
		// e.g. a host type spelled differently in Luau.
		std::function<std::string(const ClassField&)> FieldType;
		// A signal's member type in the class type (null = signals are not
		// members), e.g. "Signal<vec3>" - a host whose instances carry their
		// signals as objects (`self.Collected:Emit(...)`).
		std::function<std::string(const ClassSignal&)> SignalType;
		// The module-table member the signal names are listed in (`signal`
		// declarations lower to `$Class.<SignalsMember> = { "A", ... }` on
		// the class line); "" = signals are not allowed.
		std::string SignalsMember = "Signals";
		// Classes may extend another (`class Dog extends Animal`, and
		// `super:Method(...)` in its methods); the profile's Header types
		// the result. Off: `extends` is an error.
		bool Inheritance = false;
		// The whole class line (null = `$Class = <TableInit>; export type
		// $Class = { <members> }`): a profile whose class table and
		// instances need richer types (the script profile: a callable class
		// table, instances whose metatable carries the metamethods). The
		// line is generated text: the strict rules do not report in it.
		std::function<ClassHeader(const ClassInfo&, const ClassMembers&)> Header;
	};

	struct TranslateOptions
	{
		const ClassProfile* Profile = nullptr; // nullptr = the generic profile
		bool Manifest = false;                 // reject function / while / do-while / class
		// Script mode (a program or module the runner executes, not a host's
		// class file): a file may declare any number of classes, anywhere at
		// its top level, and each is a local of the file that the code after
		// it uses. A file whose last statement is a class still returns it.
		bool Script = false;
		// REPL mode (each input is its own chunk; implies Script): top-level
		// `let`, `const` and `local` assign globals, so a name outlives the
		// input that declared it, and a class is a global too.
		bool Repl = false;
	};

	struct TranslateResult
	{
		std::string Luau;
		SourceMap Map;
		std::vector<Diagnostic> Diagnostics; // in source order when there are many: the first 50, then one saying how many more
		std::vector<Exemption> Exemptions;
		std::vector<Range> ConstNames;      // each `const` local's name (source positions)
		std::vector<Range> Generated;       // Luau-text ranges the translator generated (type aliases, ...)
		// The lines (in order) that hold nothing but a try statement's own
		// syntax: `} catch (e) {`, `} finally {`, the `}` ending one of its
		// blocks. The code on them is the lowering's (the test for an error,
		// the catch block's call, the rethrow), so a debugger steps past them.
		std::vector<int> TryLines;
		// The lines (in order) of each `try` and `catch`: the lowering runs
		// the block as a function that starts there, which a debugger counts
		// as part of the function around it.
		std::vector<int> TryFunctionLines;
		std::optional<ClassInfo> Class;     // the file's class (the first, in script mode)
		std::vector<ClassInfo> Classes;     // every class, in order (script mode may declare several)
		// The source ends inside a block, a bracket, a comment, a long
		// string, a string continued on the next line, or an if-expression
		// still waiting for its else: an interactive prompt reads another
		// line rather than reporting the errors.
		bool Unfinished = false;
		bool HasErrors() const;
	};

	TranslateResult Translate(std::string_view source, const TranslateOptions& options = {});

	// The class profile scripts run with (cluau_runtime, `cluau script.cluau`):
	// `Name(...)` constructs an instance (each field's default evaluated
	// afresh, then the class's `Init(...)` when it declares one), methods
	// and statics are the class table's, and the class table is its
	// instances' metatable, so a method named `__tostring`, `__eq`, `__add`,
	// ... is a metamethod. Its class tables share the runtime's
	// `__cluau_meta` metatable.
	const ClassProfile& ScriptProfile();

	// "1.2.3": enters a host's cache keys / build digests, so a translator
	// change re-translates.
	const char* Version();

	inline bool IsCluauPath(std::string_view path)
	{
		return path.size() >= 6 && path.substr(path.size() - 6) == ".cluau";
	}

} // namespace cluau
