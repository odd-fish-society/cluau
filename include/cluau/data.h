#pragma once

// Value files: cluau that holds values and nothing else, for data a person
// writes and a program reads.
//
//   /// The engine small ships use.
//   return ShipPart {
//       Name = "Light engine",
//       Mass = 1200,
//       Engine = { Thrust = 40000 },
//   }
//
// A value file is a cluau file like any other to an editor or `cluau fmt`,
// but it is parsed, never run: a variable, a call or a calculation in it is
// an error. So data from someone else is only data, and a program can change
// a file a person wrote. Update() does that: the text of what did not change
// stays as it was, with its comments, its blank lines and its numbers as
// they were typed.
//
// A value is true or false, a number, text, or a table. A table holds named
// values or a list, never both.
//
// Lines and columns are 0-based; columns count bytes.

#include "cluau/cluau.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace cluau::data {

	// What a value is.
	enum class Kind : uint8_t
	{
		Boolean,
		Number,
		String,
		Table,
	};

	struct Entry;

	// One value, with everything in it.
	struct Value
	{
		Kind Is = Kind::Table;      // what it is, and so which of these holds it
		bool Boolean = false;       // a yes or no
		double Number = 0.0;        // a number
		std::string String;         // text, its escapes read
		std::vector<Entry> Entries; // a table's, in order

		// Where it is in the source it was read from; empty for a value made
		// in code.
		Range At;
		size_t Begin = 0; // the same as byte offsets
		size_t End = 0;   // (after its last byte)

		// A value made in code.
		static Value Of(bool value);
		static Value Of(double value);
		static Value Of(std::string value);
		static Value Of(const char* value) { return Of(std::string(value)); }

		// It is a table.
		bool IsTable() const { return Is == Kind::Table; }
		// A table whose entries have no names (an empty table is one too).
		bool IsList() const;
		// The value of this name in a table, or null.
		const Value* Find(std::string_view name) const;
		// Adds a named value, or an element.
		Value& Add(std::string name, Value value);
		Value& Add(Value value);

		// The same value, wherever it is written. Named values may be in any
		// order; a list's may not.
		bool operator==(const Value& other) const;
		// Not the same value.
		bool operator!=(const Value& other) const { return !(*this == other); }
	};

	// What a table holds: a named value, or an element of a list.
	struct Entry
	{
		std::string Name; // "" for a list's element
		Value Held;       // the value
		Range NameAt; // the name's place (the value's own for an element)
	};

	// `return Type { ... }`.
	struct Document
	{
		std::string Type; // "" for a bare `return { ... }`
		Range TypeAt;         // the type's place
		size_t TypeBegin = 0; // the same as a byte offset
		Value Root;           // the file's table
		std::vector<Diagnostic> Diagnostics; // every mistake, in order
		// The text could not be read as it is.
		bool HasErrors() const;
	};

	// Reads a value file. With a mistake in it, what could be read is there too.
	Document Parse(std::string_view source);
	// One value on its own: `{ 0, 50 }`, `"text"`.
	Document ParseValue(std::string_view source);

	// How new text is laid out.
	struct WriteOptions
	{
		std::string Indent = "\t"; // one level of indentation
		size_t Width = 120;        // a row longer than this takes a line for each of its values
	};

	// The whole file. In a list, a table that fits takes one line, so rows
	// read as rows; any other table takes a line for each value.
	std::string Write(std::string_view type, const Value& root, const WriteOptions& options = {});

	// `source` changed to hold `type` and `root`. What did not change keeps
	// its text. A list's elements are matched by their "Id", else by being
	// equal, else by their order, so a moved row takes its comment with it. A
	// removed value takes the comments right above it. A source that cannot
	// be read is written anew.
	std::string Update(std::string_view source, std::string_view type, const Value& root, const WriteOptions& options = {});

	// The number as the shortest text that reads back as itself. It must be
	// finite.
	std::string NumberText(double value);

} // namespace cluau::data
