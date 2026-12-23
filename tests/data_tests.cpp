#include "test.h"

#include "cluau/cluau.h"
#include "cluau/data.h"
#include "cluau/format.h"

#include <algorithm>
#include <cmath>
#include <limits>

using namespace cluau::data;

namespace {

	const char* const kEngine = "/// The engine small ships use.\n"
								"return ShipPart {\n"
								"\tName = \"Light engine\", // as players see it\n"
								"\tMass = 1_200,\n"
								"\n"
								"\tEngine = {\n"
								"\t\tThrust = 4e4,\n"
								"\t\t// measured on the test stand\n"
								"\t\tFuelBurn = 2.50,\n"
								"\t},\n"
								"\tCrew = {\n"
								"\t\t{ Id = \"a\", Role = \"Helm\" }, // first\n"
								"\t\t{ Id = \"b\", Role = \"Gunner\" },\n"
								"\t\t-- the third\n"
								"\t\t{ Id = \"c\", Role = \"Gunner\" }\n"
								"\t}\n"
								"}\n";

	// (kEngine with cluau's comments throughout.)
	std::string Engine()
	{
		std::string text = kEngine;
		text.replace(text.find("-- the"), 2, "//");
		return text;
	}

	Value& At(Value& table, const std::string& name)
	{
		for (Entry& entry : table.Entries)
			if (entry.Name == name)
				return entry.Held;
		return table.Add(name, Value());
	}

	std::string Problems(const std::string& source)
	{
		std::string out;
		for (const cluau::Diagnostic& d : Parse(source).Diagnostics)
			out += std::to_string(d.At.Begin.Line + 1) + ":" + std::to_string(d.At.Begin.Col + 1) + ": " + d.Message + "\n";
		return out;
	}

	std::string Replaced(std::string text, const std::string& from, const std::string& to)
	{
		text.replace(text.find(from), from.size(), to);
		return text;
	}

} // namespace

TEST("data: a file's type, its values and their places")
{
	const Document d = Parse(Engine());
	CHECK_EQ(d.Diagnostics.size(), (size_t)0);
	CHECK_EQ(d.Type, std::string("ShipPart"));
	CHECK_EQ(d.TypeAt.Begin.Line, 1);
	CHECK_EQ(d.Root.Entries.size(), (size_t)4);
	CHECK_EQ(d.Root.Find("Name")->String, std::string("Light engine"));
	CHECK_EQ(d.Root.Find("Mass")->Number, 1200.0);
	const Value& engine = *d.Root.Find("Engine");
	CHECK_EQ(engine.Find("Thrust")->Number, 40000.0);
	CHECK_EQ(engine.Find("FuelBurn")->At.Begin.Line, 8);
	CHECK_EQ(engine.Find("FuelBurn")->At.Begin.Col, 13);
	CHECK(d.Root.Find("Crew")->IsList());
	CHECK(!engine.IsList());
	CHECK(engine.Find("Mass") == nullptr);
	CHECK(Parse("return {}").Root.Entries.empty());
	// To every other tool it is a cluau file.
	CHECK(!cluau::Translate(Engine()).HasErrors());
	CHECK(!cluau::Format(Engine()).Changed);
}

TEST("data: text and numbers read as Luau reads them")
{
	const auto one = [](const std::string& text) { return ParseValue(text).Root; };
	CHECK_EQ(one("\"a\\n\\t\\\\\\\"\\65\\x42\\u{43}\\z  D\"").String, std::string("a\n\t\\\"ABCD"));
	CHECK_EQ(one("'it''s'").String, std::string("it")); // (and then an error)
	CHECK(ParseValue("'it''s'").HasErrors());
	CHECK_EQ(one("[[\nline\n]]").String, std::string("line\n"));
	CHECK_EQ(one("[==[a]]b]==]").String, std::string("a]]b"));
	CHECK_EQ(one("0xFF").Number, 255.0);
	CHECK_EQ(one("0b101").Number, 5.0);
	CHECK_EQ(one("-1_000.5e1").Number, -10005.0);
	CHECK_EQ(one(".5").Number, 0.5);
	CHECK(std::signbit(one("-0").Number));
	CHECK(one("true").Boolean);
	CHECK(ParseValue("\"\\u{110000}\"").HasErrors());
	CHECK(ParseValue("\"\\300\"").HasErrors());
	CHECK(ParseValue("1e999").HasErrors());
	CHECK(ParseValue("9007199254740993").HasErrors());
	const Value named = one("{ [\"a name\"] = 1, [\"end\"] = 2, b = 3; c = 4 }");
	CHECK_EQ(named.Entries.size(), (size_t)4);
	CHECK_EQ(named.Find("a name")->Number, 1.0);
	CHECK_EQ(Write("", named), std::string("return {\n\t[\"a name\"] = 1,\n\t[\"end\"] = 2,\n\tb = 3,\n\tc = 4,\n}\n"));
}

TEST("data: code is refused, and a mistake is named at its place")
{
	CHECK_EQ(Problems("return P {\n\tA = math.pi,\n\tB = 1 + 2,\n\tC = f(1, { 2 }),\n\tD = Engine,\n\tE = nil,\n\tF = `a{b}`,\n\tG = 3,\n}\n"),
		std::string("2:6: 'math' is code; a value file holds only numbers, text, true, false and tables\n"
					"3:8: '+' is code; a value file holds only numbers, text, true, false and tables\n"
					"4:6: 'f' is code; a value file holds only numbers, text, true, false and tables\n"
					"5:6: 'Engine' is a name, not a value; text needs quotes: \"Engine\"\n"
					"6:6: nil holds nothing; leave the value out\n"
					"7:6: '`a{b}`' is code; a value file holds only numbers, text, true, false and tables\n"));
	CHECK_EQ(Problems("const x = 1\nreturn P { }"), std::string("1:1: a value file is: return Type { ... }\n"));
	CHECK_EQ(Problems("return P { }\nprint(1)"), std::string("2:1: nothing follows the file's one value\n"));
	CHECK_EQ(Problems("return P {\n\tA = 1,\n\tB = 2,\n\tA = 3,\n}"), std::string("4:2: 'A' is given twice; the first is on line 2\n"));
	CHECK_EQ(Problems("return P { A = 1, 2 }"), std::string("1:19: a table holds named values or a list, not both\n"));
	CHECK_EQ(Problems("return P {\n\tA = 1\n\tB = 2,\n}"), std::string("3:2: a comma is missing before 'B'\n"));
	CHECK_EQ(Problems("return P { A = \"x\" \"y\" }"), std::string("1:20: a comma is missing before '\"y\"'\n1:20: a table holds named values or a list, not both\n"));
	CHECK_EQ(Problems("return P { A = , B = 2 }"), std::string("1:16: a value is missing before ','\n"));
	CHECK_EQ(Problems("return P {\n\tA = { 1, 2,\n"), std::string("2:6: this { has no }\n1:10: this { has no }\n"));
	CHECK_EQ(Problems("return P { end = 1 }"), std::string("1:12: 'end' is a word of the language; as a name it is written [\"end\"]\n"));
	CHECK_EQ(Problems("return P { [1] = 2, B = 3 }"), std::string("1:13: a name in brackets is text: [\"some name\"] = value\n"));
	// Far too deep for the stack is an error too.
	CHECK(Parse("return " + std::string(100000, '{') + std::string(100000, '}')).HasErrors());
}

TEST("data: a new file has rows on a line each, and its tables apart")
{
	Value root;
	root.Add("Name", Value::Of("Kestrel"));
	Value& rows = root.Add("Sections", Value());
	Value& cell = rows.Add(Value());
	cell.Add("Id", Value::Of("bow"));
	Value& at = cell.Add("Cell", Value());
	at.Add(Value::Of(0.0));
	at.Add(Value::Of(-1.5));
	Value& engine = root.Add("Engine", Value());
	engine.Add("On", Value::Of(true));
	root.Add("Mass", Value::Of(0.1));
	const std::string text = "return Ship {\n"
							 "\tName = \"Kestrel\",\n"
							 "\n"
							 "\tSections = {\n"
							 "\t\t{ Id = \"bow\", Cell = { 0, -1.5 } },\n"
							 "\t},\n"
							 "\n"
							 "\tEngine = {\n"
							 "\t\tOn = true,\n"
							 "\t},\n"
							 "\n"
							 "\tMass = 0.1,\n"
							 "}\n";
	CHECK_EQ(Write("Ship", root), text);
	CHECK(Parse(text).Root == root);
	CHECK(!cluau::Format(text).Changed);
	// A row too long for its line takes one for each value.
	cell.Add("Note", Value::Of(std::string(120, 'n')));
	CHECK(Write("Ship", root).find("\t\t{\n\t\t\tId = \"bow\",\n\t\t\tCell = { 0, -1.5 },\n\t\t\tNote = ") != std::string::npos);
}

TEST("data: numbers are written as their shortest text")
{
	for (const auto& [value, text] : std::vector<std::pair<double, std::string>>{ { 0.0, "0" }, { -0.0, "-0" }, { 40000.0, "40000" }, { 2.5, "2.5" },
			 { 0.1, "0.1" }, { -1e6, "-1000000" }, { 1e300, "1e+300" }, { 1.0 / 3.0, "0.3333333333333333" } })
	{
		CHECK_EQ(NumberText(value), text);
		CHECK_EQ(ParseValue(NumberText(value)).Root.Number, value);
	}
	for (const double value : { std::numeric_limits<double>::max(), std::numeric_limits<double>::denorm_min(), 5e-324, 123456789.123456789 })
		CHECK_EQ(ParseValue(NumberText(value)).Root.Number, value);
}

TEST("data: a change touches only what it changes")
{
	const std::string engine = Engine();
	Value root = Parse(engine).Root;
	CHECK_EQ(Update(engine, "ShipPart", root), engine);

	Value next = root;
	At(At(next, "Engine"), "FuelBurn") = Value::Of(3.0);
	CHECK_EQ(Update(engine, "ShipPart", next), Replaced(engine, "2.50", "3"));

	// Named values may come in any order, and that is no change.
	next = root;
	std::reverse(next.Entries.begin(), next.Entries.end());
	CHECK(next == root);
	CHECK_EQ(Update(engine, "ShipPart", next), engine);

	// The type alone.
	CHECK_EQ(Update(engine, "Hull", root), Replaced(engine, "ShipPart", "Hull"));
	CHECK_EQ(Update("return { A = 1 }\n", "P", Parse("return { A = 1 }").Root), std::string("return P { A = 1 }\n"));
}

TEST("data: values added and removed keep the file's own layout")
{
	const std::string engine = Engine();
	Value next = Parse(engine).Root;
	Value& block = At(next, "Engine");
	block.Entries.erase(block.Entries.begin() + 1); // FuelBurn, and the comment above it
	block.Add("Sound", Value::Of("hum"));
	CHECK_EQ(Update(engine, "ShipPart", next), Replaced(engine, "\t\t// measured on the test stand\n\t\tFuelBurn = 2.50,\n", "\t\tSound = \"hum\",\n"));

	// The last of a list without a comma after it.
	next = Parse(engine).Root;
	Value& row = At(next, "Crew").Add(Value());
	row.Add("Id", Value::Of("d"));
	CHECK_EQ(Update(engine, "ShipPart", next),
		Replaced(engine, "{ Id = \"c\", Role = \"Gunner\" }\n", "{ Id = \"c\", Role = \"Gunner\" },\n\t\t{ Id = \"d\" }\n"));

	// In a row.
	next = Parse(engine).Root;
	At(At(next, "Crew").Entries[1].Held, "Seat") = Value::Of(2.0);
	CHECK_EQ(Update(engine, "ShipPart", next), Replaced(engine, "{ Id = \"b\", Role = \"Gunner\" }", "{ Id = \"b\", Role = \"Gunner\", Seat = 2 }"));
	At(next, "Crew").Entries[1].Held.Entries.resize(1);
	CHECK_EQ(Update(engine, "ShipPart", next), Replaced(engine, "{ Id = \"b\", Role = \"Gunner\" }", "{ Id = \"b\" }"));

	// A row with rows of its own: on its line while they fit, and then as a
	// new one is written.
	const std::string rows = "return P {\n\tA = {\n\t\t{ Is = \"Column\" }, // left\n\t},\n}\n";
	next = Parse(rows).Root;
	Value& children = At(next, "A").Entries[0].Held.Add("Children", ParseValue("{ { Is = \"Button\" } }").Root);
	std::string held = Update(rows, "P", next);
	CHECK_EQ(held, Replaced(rows, "\"Column\" }", "\"Column\", Children = { { Is = \"Button\" } } }"));
	for (int i = 0; i < 5; i++)
		children.Add(ParseValue("{ Is = \"Text\", Text = \"Words\" }").Root);
	held = Update(held, "P", next);
	CHECK_EQ(held, Replaced(Write("P", next), "\t\t},\n\t},\n}", "\t\t}, // left\n\t},\n}"));
	// One that is over lines already takes another member at its own depth.
	const std::string split = "return P {\n\tA = {\n\t\t{ Is = \"Column\", More = {\n\t\t\t1, // one\n\t\t} },\n\t},\n}\n";
	next = Parse(split).Root;
	At(next, "A").Entries[0].Held.Add("Children", ParseValue("{ { Is = \"Button\" } }").Root);
	CHECK_EQ(Update(split, "P", next), Replaced(split, "\t\t} }", "\t\t}, Children = {\n\t\t\t{ Is = \"Button\" },\n\t\t} }"));

	// A table that had nothing, and one that has nothing left.
	CHECK_EQ(Update("return P {}\n", "P", ParseValue("{ A = 1 }").Root), std::string("return P {\n\tA = 1,\n}\n"));
	CHECK_EQ(Update("return P { A = { 1, 2 } }\n", "P", ParseValue("{ A = {} }").Root), std::string("return P { A = {} }\n"));
}

TEST("data: a moved or renamed row keeps its text and its comment")
{
	const std::string engine = Engine();
	Value next = Parse(engine).Root;
	Value& crew = At(next, "Crew");
	std::swap(crew.Entries[0], crew.Entries[2]);
	At(crew.Entries[2].Held, "Role") = Value::Of("Engineer");
	CHECK_EQ(Update(engine, "ShipPart", next),
		engine.substr(0, engine.find("\t\t{ Id = \"a\"")) + "\t\t// the third\n"
														  "\t\t{ Id = \"c\", Role = \"Gunner\" },\n"
														  "\t\t{ Id = \"b\", Role = \"Gunner\" },\n"
														  "\t\t{ Id = \"a\", Role = \"Engineer\" } // first\n"
														  "\t}\n"
														  "}\n");
	next = Parse(engine).Root;
	At(At(next, "Crew").Entries[0].Held, "Id") = Value::Of("captain");
	CHECK_EQ(Update(engine, "ShipPart", next), Replaced(engine, "\"a\"", "\"captain\""));

	// Rows without ids: one removed from the middle leaves the rest.
	const std::string list = "return P {\n\tA = {\n\t\t{ 1, 1 }, // one\n\t\t{ 2, 2 }, // two\n\t\t{ 3, 3 }, // three\n\t},\n}\n";
	next = Parse(list).Root;
	Value& rows = At(next, "A");
	rows.Entries.erase(rows.Entries.begin() + 1);
	CHECK_EQ(Update(list, "P", next), Replaced(list, "\t\t{ 2, 2 }, // two\n", ""));
}

TEST("class attributes take arguments")
{
	const cluau::TranslateResult r = cluau::Translate("class Gun {\n\t/// Shots.\n\t@range(0, 50) @unit(\"shots/s\")\n\tRate: number = 2\n\t@export Name: string = \"\"\n}\n");
	CHECK(!r.HasErrors());
	const cluau::ClassField& rate = r.Classes[0].Fields[0];
	CHECK_EQ(rate.Attributes.size(), (size_t)2);
	CHECK_EQ(rate.Attributes[0].Name, std::string("range"));
	CHECK_EQ(rate.Attributes[0].Arguments, std::string("0, 50"));
	CHECK_EQ(rate.Attributes[0].At.Begin.Line, 2);
	CHECK_EQ(rate.Attributes[1].Arguments, std::string("\"shots/s\""));
	CHECK_EQ(ParseValue("{" + rate.Attributes[0].Arguments + "}").Root.Entries[1].Held.Number, 50.0);
	CHECK_EQ(r.Classes[0].Fields[1].Attributes[0].Name, std::string("export"));
	CHECK_EQ(r.Classes[0].Fields[1].Attributes[0].Arguments, std::string());
	CHECK(cluau::Translate("class G {\n\t@range(0, 5\n\tRate: number = 2\n}\n").HasErrors());
}
