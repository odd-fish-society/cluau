// Value files (cluau/data.h): a reader that accepts values only and keeps
// where each one is, and a writer that changes a source's text by pieces.
// Update() cuts each table into chunks, one for each entry with the comments
// above it and beside it, and puts the chunks of the new value together.

#include "cluau/data.h"
#include "Lexer.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <unordered_map>

namespace cluau::data {

	using detail::Token;
	using detail::TokenKind;

	namespace {

		// Deeper than any data; what keeps a hostile file off the stack's end.
		constexpr int kMaxDepth = 100;

		bool IsReserved(std::string_view name)
		{
			static constexpr const char* kWords[] = { "and", "break", "do", "else", "elseif", "end", "false", "for", "function", "if", "in", "local",
				"nil", "not", "or", "repeat", "return", "then", "true", "until", "while" };
			return std::any_of(std::begin(kWords), std::end(kWords), [&](const char* word) { return name == word; });
		}

		bool IsBareName(std::string_view name)
		{
			if (name.empty() || IsReserved(name) || (name[0] >= '0' && name[0] <= '9'))
				return false;
			return std::all_of(name.begin(), name.end(), [](char c) {
				return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
			});
		}

		void AppendUtf8(std::string& out, unsigned code)
		{
			if (code < 0x80)
				out += (char)code;
			else if (code < 0x800)
			{
				out += (char)(0xC0 | (code >> 6));
				out += (char)(0x80 | (code & 0x3F));
			}
			else if (code < 0x10000)
			{
				out += (char)(0xE0 | (code >> 12));
				out += (char)(0x80 | ((code >> 6) & 0x3F));
				out += (char)(0x80 | (code & 0x3F));
			}
			else
			{
				out += (char)(0xF0 | (code >> 18));
				out += (char)(0x80 | ((code >> 12) & 0x3F));
				out += (char)(0x80 | ((code >> 6) & 0x3F));
				out += (char)(0x80 | (code & 0x3F));
			}
		}

		int HexDigit(char c)
		{
			if (c >= '0' && c <= '9')
				return c - '0';
			if (c >= 'a' && c <= 'f')
				return c - 'a' + 10;
			if (c >= 'A' && c <= 'F')
				return c - 'A' + 10;
			return -1;
		}

		// A quoted string's text; nothing when an escape is not one of Luau's.
		std::optional<std::string> Unquote(std::string_view text)
		{
			text = text.substr(1, text.size() - 2);
			std::string out;
			out.reserve(text.size());
			for (size_t i = 0; i < text.size(); i++)
			{
				if (text[i] != '\\')
				{
					out += text[i];
					continue;
				}
				if (++i >= text.size())
					return std::nullopt;
				switch (const char c = text[i])
				{
				case 'a': out += '\a'; break;
				case 'b': out += '\b'; break;
				case 'f': out += '\f'; break;
				case 'n': out += '\n'; break;
				case 'r': out += '\r'; break;
				case 't': out += '\t'; break;
				case 'v': out += '\v'; break;
				case '\r':
					out += '\n';
					if (i + 1 < text.size() && text[i + 1] == '\n')
						i++;
					break;
				case 'z':
					while (i + 1 < text.size() && std::strchr(" \t\r\n\v\f", text[i + 1]) != nullptr && text[i + 1] != '\0')
						i++;
					break;
				case 'x':
				{
					if (i + 2 >= text.size() || HexDigit(text[i + 1]) < 0 || HexDigit(text[i + 2]) < 0)
						return std::nullopt;
					out += (char)(HexDigit(text[i + 1]) * 16 + HexDigit(text[i + 2]));
					i += 2;
					break;
				}
				case 'u':
				{
					if (++i >= text.size() || text[i] != '{')
						return std::nullopt;
					unsigned code = 0;
					size_t digits = 0;
					for (i++; i < text.size() && HexDigit(text[i]) >= 0 && code <= 0x10FFFF; i++, digits++)
						code = code * 16 + (unsigned)HexDigit(text[i]);
					if (digits == 0 || code > 0x10FFFF || i >= text.size() || text[i] != '}')
						return std::nullopt;
					AppendUtf8(out, code);
					break;
				}
				default:
					if (c >= '0' && c <= '9')
					{
						int code = 0;
						size_t n = 0;
						for (; n < 3 && i + n < text.size() && text[i + n] >= '0' && text[i + n] <= '9'; n++)
							code = code * 10 + (text[i + n] - '0');
						if (code > 255)
							return std::nullopt;
						out += (char)code;
						i += n - 1;
					}
					else
						out += c; // \\, \", \', a line break
				}
			}
			return out;
		}

		// `[[...]]`, `[=[...]=]`: its text, without a first line break.
		std::string LongText(std::string_view text)
		{
			const size_t open = text.find('[', 1) + 1;
			text = text.substr(open, text.size() - 2 * open);
			if (text.substr(0, 2) == "\r\n")
				text.remove_prefix(2);
			else if (text.substr(0, 1) == "\n")
				text.remove_prefix(1);
			return std::string(text);
		}

		std::optional<double> NumberOf(std::string_view text)
		{
			std::string digits;
			for (const char c : text)
				if (c != '_')
					digits += c;
			if (digits.size() > 2 && digits[0] == '0' && std::strchr("xXbB", digits[1]) != nullptr)
			{
				const int base = digits[1] == 'x' || digits[1] == 'X' ? 16 : 2;
				unsigned long long whole = 0;
				const char* const end = digits.data() + digits.size();
				const auto [stop, error] = std::from_chars(digits.data() + 2, end, whole, base);
				if (error != std::errc() || stop != end)
					return std::nullopt;
				return (double)whole;
			}
			const char* begin = digits.c_str();
			char* stop = nullptr;
			const double value = std::strtod(begin, &stop);
			if (digits.empty() || stop != begin + digits.size() || !std::isfinite(value))
				return std::nullopt;
			return value;
		}

		class Reader
		{
		public:
			Reader(std::string_view source, Document& out) : m_Source(source), m_Out(out)
			{
				for (Token& token : detail::Lex(source, out.Diagnostics))
					if (!token.IsComment())
						m_Tokens.push_back(token);
			}

			void File()
			{
				if (!m_Out.Diagnostics.empty())
					return; // the text itself is broken: what follows would be noise
				if (!Now().Is("return"))
				{
					Error(Now(), "a value file is: return Type { ... }");
					return;
				}
				m_At++;
				if (Now().Kind == TokenKind::Name && !IsReserved(Now().Text))
				{
					m_Out.Type = std::string(Now().Text);
					m_Out.TypeAt = RangeOf(Now());
					m_Out.TypeBegin = Now().Begin;
					m_At++;
				}
				if (!Now().Is("{"))
				{
					Error(Now(), "a value file is: return Type { ... }");
					return;
				}
				Read(m_Out.Root, 0);
				if (Now().Is(";"))
					m_At++;
				if (Now().Kind != TokenKind::Eof && !m_Out.HasErrors())
					Error(Now(), "nothing follows the file's one value");
			}

			void One()
			{
				if (!m_Out.Diagnostics.empty())
					return;
				Read(m_Out.Root, 0);
				if (Now().Kind != TokenKind::Eof && !m_Out.HasErrors())
					Error(Now(), "nothing follows the value");
			}

		private:
			const Token& Now() const { return m_Tokens[std::min(m_At, m_Tokens.size() - 1)]; }
			const Token& Next() const { return m_Tokens[std::min(m_At + 1, m_Tokens.size() - 1)]; }

			static Range RangeOf(const Token& token) { return { { token.Line, token.Col }, { token.EndLine, token.EndCol } }; }
			void Error(const Token& token, std::string message) { m_Out.Diagnostics.push_back({ RangeOf(token), std::move(message), false }); }

			static std::string Shown(const Token& token)
			{
				if (token.Kind == TokenKind::Eof)
					return "the file's end";
				const size_t line = token.Text.find('\n');
				return "'" + std::string(token.Text.substr(0, std::min(line, (size_t)40))) + "'";
			}

			// To the end of the entry that could not be read: the next
			// separator or closing brace of this table.
			void Skip()
			{
				int depth = 0;
				for (; Now().Kind != TokenKind::Eof; m_At++)
				{
					if (depth == 0 && (Now().Is(",") || Now().Is(";") || Now().Is("}")))
						return;
					if (Now().Is("{") || Now().Is("(") || Now().Is("["))
						depth++;
					else if (Now().Is("}") || Now().Is(")") || Now().Is("]"))
						depth--;
				}
			}

			bool EndsValue(const Token& token) const
			{
				return token.Is(",") || token.Is(";") || token.Is("}") || token.Is("]") || token.Kind == TokenKind::Eof;
			}

			// (After a value: a comma is missing, not code.)
			static bool BeginsValue(const Token& token)
			{
				return token.Is("{") || token.Kind == TokenKind::String || token.Kind == TokenKind::LongString || token.Kind == TokenKind::Number;
			}

			void Close(Value& out, const Token& first, const Token& last)
			{
				out.At = { { first.Line, first.Col }, { last.EndLine, last.EndCol } };
				out.Begin = first.Begin;
				out.End = last.End;
			}

			bool Read(Value& out, int depth)
			{
				const Token& first = Now();
				if (first.Is("{"))
					return ReadTable(out, depth);
				Close(out, first, first);
				if (first.Is("true") || first.Is("false"))
				{
					out.Is = Kind::Boolean;
					out.Boolean = first.Is("true");
				}
				else if (first.Kind == TokenKind::String || first.Kind == TokenKind::LongString)
				{
					out.Is = Kind::String;
					if (first.Kind == TokenKind::LongString)
						out.String = LongText(first.Text);
					else if (std::optional<std::string> text = Unquote(first.Text))
						out.String = std::move(*text);
					else
					{
						Error(first, "this text has an escape that is not one (\\\\ is a backslash)");
						m_At++;
						return true; // read on: only its text is unknown
					}
				}
				else if (first.Kind == TokenKind::Number || (first.Is("-") && Next().Kind == TokenKind::Number))
				{
					const bool negative = first.Is("-");
					if (negative)
						m_At++;
					const std::optional<double> number = NumberOf(Now().Text);
					Close(out, first, Now());
					out.Is = Kind::Number;
					if (!number)
						Error(Now(), Shown(Now()) + " is not a number that can be held");
					else
					{
						out.Number = negative ? -*number : *number;
						if (std::abs(*number) >= 9007199254740992.0 && std::floor(*number) == *number && Now().Text.find_first_of(".eE") == std::string_view::npos)
							Error(Now(), "a whole number this large does not keep its last digits");
					}
				}
				else
				{
					if (first.Is("nil"))
						Error(first, "nil holds nothing; leave the value out");
					else if (first.Kind == TokenKind::Name && !IsReserved(first.Text) && EndsValue(Next()))
						Error(first, "'" + std::string(first.Text) + "' is a name, not a value; text needs quotes: \"" + std::string(first.Text) + "\"");
					else if (EndsValue(first))
						Error(first, "a value is missing before " + Shown(first));
					else
						Error(first, Shown(first) + " is code; a value file holds only numbers, text, true, false and tables");
					return false;
				}
				m_At++;
				if (!EndsValue(Now()) && !BeginsValue(Now()) && Now().Line == m_Tokens[m_At - 1].EndLine && !(Now().Kind == TokenKind::Name && Next().Is("=")))
				{
					Error(Now(), Shown(Now()) + " is code; a value file holds only numbers, text, true, false and tables");
					return false;
				}
				return true;
			}

			bool ReadTable(Value& out, int depth)
			{
				const Token& open = Now();
				out.Is = Kind::Table;
				if (depth >= kMaxDepth)
				{
					Error(open, "tables inside tables go " + std::to_string(kMaxDepth) + " deep at most");
					m_At = m_Tokens.size() - 1;
					return false;
				}
				m_At++;
				std::unordered_map<std::string, int> lines; // each name's line
				while (!Now().Is("}"))
				{
					if (Now().Kind == TokenKind::Eof)
					{
						Error(open, "this { has no }");
						Close(out, open, Now());
						return false;
					}
					Entry entry;
					bool named = false;
					const Token& start = Now();
					if (start.Kind == TokenKind::Name && Next().Is("="))
					{
						named = true;
						entry.Name = std::string(start.Text);
						entry.NameAt = RangeOf(start);
						if (IsReserved(start.Text))
							Error(start, "'" + entry.Name + "' is a word of the language; as a name it is written [\"" + entry.Name + "\"]");
						m_At += 2;
					}
					else if (start.Is("["))
					{
						named = true;
						m_At++;
						const Token& name = Now();
						std::optional<std::string> text;
						if (name.Kind == TokenKind::String)
							text = Unquote(name.Text);
						entry.NameAt = RangeOf(name);
						m_At++;
						if (!text || text->empty() || !Now().Is("]") || !Next().Is("="))
						{
							Error(name, "a name in brackets is text: [\"some name\"] = value");
							m_At = (size_t)(&start - m_Tokens.data());
							Skip();
							if (Now().Is(",") || Now().Is(";"))
								m_At++;
							continue;
						}
						entry.Name = std::move(*text);
						m_At += 2;
					}
					const bool read = Read(entry.Held, depth + 1);
					if (!named)
						entry.NameAt = entry.Held.At;
					if (!read)
						Skip();
					else
					{
						if (!out.Entries.empty() && out.Entries.front().Name.empty() == named)
							Error(start, "a table holds named values or a list, not both");
						else if (named)
						{
							const auto [first, added] = lines.emplace(entry.Name, entry.NameAt.Begin.Line);
							if (!added)
								Error(start, "'" + entry.Name + "' is given twice; the first is on line " + std::to_string(first->second + 1));
							else
								out.Entries.push_back(std::move(entry));
						}
						else
							out.Entries.push_back(std::move(entry));
					}
					if (Now().Is(",") || Now().Is(";"))
						m_At++;
					else if (!Now().Is("}") && Now().Kind != TokenKind::Eof)
					{
						Error(Now(), "a comma is missing before " + Shown(Now()));
						if (Now().Is("]") || Now().Is(")"))
							m_At++; // nothing it could begin
					}
				}
				Close(out, open, Now());
				m_At++;
				return true;
			}

			std::string_view m_Source;
			Document& m_Out;
			std::vector<Token> m_Tokens;
			size_t m_At = 0;
		};

		// ── writing ────────────────────────────────────────────────────────

		std::string Quote(std::string_view text)
		{
			std::string out = "\"";
			for (size_t i = 0; i < text.size(); i++)
			{
				const unsigned char c = (unsigned char)text[i];
				switch (c)
				{
				case '"': out += "\\\""; break;
				case '\\': out += "\\\\"; break;
				case '\n': out += "\\n"; break;
				case '\r': out += "\\r"; break;
				case '\t': out += "\\t"; break;
				default:
					if (c < 0x20 || c == 0x7F)
					{
						static constexpr char kHex[] = "0123456789abcdef";
						out += "\\x";
						out += kHex[c >> 4];
						out += kHex[c & 15];
					}
					else
						out += (char)c;
				}
			}
			return out + "\"";
		}

		std::string NameText(const std::string& name) { return IsBareName(name) ? name : "[" + Quote(name) + "]"; }

		class Writer
		{
		public:
			explicit Writer(const WriteOptions& options) : m_Options(options) {}

			std::string Indent(int level) const
			{
				std::string out;
				for (int i = 0; i < level; i++)
					out += m_Options.Indent;
				return out;
			}

			// The value on one line.
			std::string OneLine(const Value& value) const
			{
				switch (value.Is)
				{
				case Kind::Boolean: return value.Boolean ? "true" : "false";
				case Kind::Number: return NumberText(value.Number);
				case Kind::String: return Quote(value.String);
				case Kind::Table: break;
				}
				if (value.Entries.empty())
					return "{}";
				std::string out = "{ ";
				for (size_t i = 0; i < value.Entries.size(); i++)
					out += (i > 0 ? ", " : "") + OneLine(value.Entries[i]);
				return out + " }";
			}
			std::string OneLine(const Entry& entry) const { return (entry.Name.empty() ? std::string() : NameText(entry.Name) + " = ") + OneLine(entry.Held); }

			// Whether a value's text has room on a line at `level`, after
			// `before` characters of it.
			bool Fits(const std::string& line, int level, size_t before) const
			{
				const size_t tab = m_Options.Indent == "\t" ? 4 : m_Options.Indent.size();
				return (size_t)level * tab + before + line.size() + 1 <= m_Options.Width;
			}

			// How the value is written at `level` (the level of its line).
			// `row`: it is a list's element, or inside one that is on a line.
			std::string Text(const Value& value, int level, bool row, size_t before) const
			{
				if (!value.IsTable() || value.Entries.empty())
					return OneLine(value);
				const bool list = value.Entries.front().Name.empty();
				const bool scalars = std::none_of(value.Entries.begin(), value.Entries.end(), [](const Entry& entry) { return entry.Held.IsTable(); });
				if (row || (list && scalars))
					if (std::string line = OneLine(value); Fits(line, level, before))
						return line;
				std::string out = "{\n";
				bool first = true, afterLines = false;
				for (const Entry& entry : value.Entries)
				{
					const std::string text = Named(entry, level + 1);
					const bool lines = text.find('\n') != std::string::npos;
					// The file's own tables stand apart from what is around them.
					if (level == 0 && !list && !first && (lines || afterLines))
						out += "\n";
					out += Indent(level + 1) + text + ",\n";
					first = false;
					afterLines = lines;
				}
				return out + Indent(level) + "}";
			}

			// `Name = value`, or an element.
			std::string Named(const Entry& entry, int level) const
			{
				const std::string name = entry.Name.empty() ? std::string() : NameText(entry.Name) + " = ";
				return name + Text(entry.Held, level, entry.Name.empty(), name.size());
			}

		private:
			const WriteOptions& m_Options;
		};

		// ── changing a source ──────────────────────────────────────────────

		class Updater
		{
		public:
			Updater(std::string_view source, const WriteOptions& options) : m_Source(source), m_Writer(options)
			{
				std::vector<Diagnostic> ignored;
				m_Tokens = detail::Lex(source, ignored);
			}

			// The text of `old`, a value of the source, made to hold `now`.
			std::string Changed(const Value& old, const Value& now, int level, bool row)
			{
				if (old == now)
					return Slice(old.Begin, old.End);
				if (!old.IsTable() || !now.IsTable() || old.Entries.empty() || now.Entries.empty() || old.IsList() != now.IsList())
					return m_Writer.Text(now, level, row, 0);
				// A row on one line stays on it, or is written anew when it
				// has no room there.
				const bool line = row && !IsSplit(old);
				if (line && !m_Writer.Fits(m_Writer.OneLine(now), level, 0))
					return m_Writer.Text(now, level, true, 0);

				const std::vector<Chunk> chunks = Cut(old);
				const std::vector<int> from = now.IsList() ? MatchList(old, now) : MatchNames(old, now);
				const size_t head = chunks.front().Begin;
				std::string out = Slice(old.Begin, head);
				const bool lined = out.find('\n') != std::string::npos;
				const bool ended = chunks.back().Separator != std::string::npos;
				for (size_t i = 0; i < now.Entries.size(); i++)
				{
					const Entry& entry = now.Entries[i];
					const bool last = i + 1 == now.Entries.size();
					const bool separated = !last || ended;
					if (from[i] < 0)
					{
						const bool fresh = !out.empty() && out.back() == '\n';
						// (On the table's own line it is no deeper than the line is.)
						const std::string text = line ? m_Writer.OneLine(entry) : m_Writer.Named(entry, fresh ? level + 1 : level);
						if (fresh)
						{
							if (level == 0 && text.find('\n') != std::string::npos && !entry.Name.empty() && i > 0)
								out += "\n";
							out += m_Writer.Indent(level + 1) + text + (separated ? "," : "") + "\n";
						}
						else
							out += " " + text + (separated ? "," : "");
						continue;
					}
					const Entry& was = old.Entries[(size_t)from[i]];
					const Chunk& chunk = chunks[(size_t)from[i]];
					const std::string value = Changed(was.Held, entry.Held, lined ? level + 1 : level, entry.Name.empty() || row);
					out += Slice(chunk.Begin, was.Held.Begin) + value;
					if (chunk.Separator == std::string::npos)
						out += (separated ? "," : "") + Slice(was.Held.End, chunk.End);
					else if (separated)
						out += Slice(was.Held.End, chunk.End);
					else
						out += Slice(was.Held.End, chunk.Separator) + Slice(chunk.Separator + 1, chunk.End);
				}
				return out + Slice(chunks.back().End, old.End);
			}

		private:
			// An entry's text, with the comments above it and after it on its
			// line. The chunks touch: each begins where the one before ends.
			struct Chunk
			{
				size_t Begin = 0;
				size_t End = 0;
				size_t Separator = std::string::npos;
			};

			// Whether a table's text goes over lines or has a comment in it.
			bool IsSplit(const Value& table) const
			{
				if (m_Source.substr(table.Begin, table.End - table.Begin).find('\n') != std::string_view::npos)
					return true;
				for (size_t i = TokenAt(table.Begin); i < m_Tokens.size() && m_Tokens[i].Begin < table.End; i++)
					if (m_Tokens[i].IsComment())
						return true;
				return false;
			}

			std::string Slice(size_t begin, size_t end) const { return std::string(m_Source.substr(begin, end - begin)); }

			// The token at or after `offset`.
			size_t TokenAt(size_t offset) const
			{
				return (size_t)(std::lower_bound(m_Tokens.begin(), m_Tokens.end(), offset, [](const Token& token, size_t at) { return token.Begin < at; }) -
				                m_Tokens.begin());
			}

			// From `offset`, to after its line's break when only comments of
			// that line are left on it; else `offset`.
			size_t LineEnd(size_t offset) const
			{
				size_t at = offset;
				for (size_t i = TokenAt(offset); i < m_Tokens.size(); i++)
				{
					const Token& token = m_Tokens[i];
					const size_t to = token.Kind == TokenKind::Eof ? m_Source.size() : token.Begin;
					if (const size_t line = m_Source.substr(at, to - at).find('\n'); line != std::string_view::npos)
						return at + line + 1;
					if (!token.IsComment())
						return offset;
					at = token.End;
				}
				return offset;
			}

			std::vector<Chunk> Cut(const Value& table) const
			{
				std::vector<Chunk> chunks;
				size_t begin = LineEnd(table.Begin + 1);
				for (const Entry& entry : table.Entries)
				{
					Chunk chunk;
					chunk.Begin = begin;
					chunk.End = entry.Held.End;
					size_t next = TokenAt(entry.Held.End);
					while (next < m_Tokens.size() && m_Tokens[next].IsComment())
						next++;
					if (next < m_Tokens.size() && (m_Tokens[next].Is(",") || m_Tokens[next].Is(";")))
					{
						chunk.Separator = m_Tokens[next].Begin;
						chunk.End = m_Tokens[next].End;
					}
					chunk.End = LineEnd(chunk.End);
					begin = chunk.End;
					chunks.push_back(chunk);
				}
				return chunks;
			}

			static std::vector<int> MatchNames(const Value& old, const Value& now)
			{
				std::vector<int> from;
				for (const Entry& entry : now.Entries)
				{
					const auto it = std::find_if(old.Entries.begin(), old.Entries.end(), [&](const Entry& was) { return was.Name == entry.Name; });
					from.push_back(it == old.Entries.end() ? -1 : (int)(it - old.Entries.begin()));
				}
				return from;
			}

			static std::vector<int> MatchList(const Value& old, const Value& now)
			{
				std::vector<int> from(now.Entries.size(), -1);
				std::vector<bool> taken(old.Entries.size(), false);
				const auto match = [&](const auto& same) {
					size_t next = 0; // most lists change in one place: look on from the last match first
					for (size_t i = 0; i < from.size(); i++)
						for (size_t n = 0; from[i] < 0 && n < taken.size(); n++)
							if (const size_t j = (next + n) % taken.size(); !taken[j] && same(old.Entries[j].Held, now.Entries[i].Held))
							{
								from[i] = (int)j;
								taken[j] = true;
								next = j + 1;
							}
				};
				match([](const Value& a, const Value& b) {
					const Value *x = a.Find("Id"), *y = b.Find("Id");
					return x && y && *x == *y;
				});
				match([](const Value& a, const Value& b) { return a == b; });
				// What is left changed in place: the first with the first.
				size_t j = 0;
				for (int& at : from)
				{
					while (j < taken.size() && taken[j])
						j++;
					if (at < 0 && j < taken.size())
					{
						at = (int)j;
						taken[j] = true;
					}
				}
				return from;
			}

			std::string_view m_Source;
			std::vector<Token> m_Tokens;
			Writer m_Writer;
		};

	} // namespace

	// ── the values ─────────────────────────────────────────────────────────

	Value Value::Of(bool value)
	{
		data::Value out;
		out.Is = Kind::Boolean;
		out.Boolean = value;
		return out;
	}

	Value Value::Of(double value)
	{
		data::Value out;
		out.Is = Kind::Number;
		out.Number = value;
		return out;
	}

	Value Value::Of(std::string value)
	{
		data::Value out;
		out.Is = Kind::String;
		out.String = std::move(value);
		return out;
	}

	Value Value::Of(const char* value) { return Of(std::string(value)); }

	bool Value::IsList() const { return IsTable() && (Entries.empty() || Entries.front().Name.empty()); }

	const Value* Value::Find(std::string_view name) const
	{
		if (name.empty())
			return nullptr;
		for (const Entry& entry : Entries)
			if (entry.Name == name)
				return &entry.Held;
		return nullptr;
	}

	Value& Value::Add(std::string name, Value value)
	{
		Entries.push_back({ std::move(name), std::move(value), {} });
		return Entries.back().Held;
	}

	Value& Value::Add(Value value) { return Add(std::string(), std::move(value)); }

	bool Value::operator==(const Value& other) const
	{
		if (Is != other.Is)
			return false;
		switch (Is)
		{
		case Kind::Boolean: return Boolean == other.Boolean;
		case Kind::Number: return Number == other.Number && std::signbit(Number) == std::signbit(other.Number);
		case Kind::String: return String == other.String;
		case Kind::Table: break;
		}
		if (Entries.size() != other.Entries.size())
			return false;
		for (size_t i = 0; i < Entries.size(); i++)
		{
			if (Entries[i].Name == other.Entries[i].Name)
			{
				if (Entries[i].Held != other.Entries[i].Held)
					return false;
				continue;
			}
			const Value* same = other.Find(Entries[i].Name);
			if (!same || Entries[i].Held != *same)
				return false;
		}
		return true;
	}

	bool Document::HasErrors() const
	{
		return std::any_of(Diagnostics.begin(), Diagnostics.end(), [](const Diagnostic& diagnostic) { return !diagnostic.Warning; });
	}

	Document Parse(std::string_view source)
	{
		Document out;
		Reader(source, out).File();
		return out;
	}

	Document ParseValue(std::string_view source)
	{
		Document out;
		Reader(source, out).One();
		return out;
	}

	std::string NumberText(double value)
	{
		if (value == 0.0)
			return std::signbit(value) ? "-0" : "0";
		// A whole number in full, while every digit of it is known.
		if (std::floor(value) == value && std::abs(value) < 9007199254740992.0)
			return std::to_string((long long)value);
		// (std::to_chars has no floating point on the older systems cluau
		// supports; 17 digits always read back.)
		char text[64];
		for (int digits = 1; digits <= 17; digits++)
		{
			std::snprintf(text, sizeof(text), "%.*g", digits, value);
			if (std::strtod(text, nullptr) == value)
				break;
		}
		return text;
	}

	std::string Write(std::string_view type, const Value& root, const WriteOptions& options)
	{
		return "return " + (type.empty() ? std::string() : std::string(type) + " ") + Writer(options).Text(root, 0, false, 0) + "\n";
	}

	std::string Update(std::string_view source, std::string_view type, const Value& root, const WriteOptions& options)
	{
		const Document old = Parse(source);
		if (old.HasErrors())
			return Write(type, root, options);
		std::string text(source.substr(0, old.Root.Begin));
		if (old.Type != type)
		{
			// `return Type {`: the name's own bytes, or the place for one.
			const std::string_view before = source.substr(0, old.Root.Begin);
			if (old.Type.empty())
				text += (before.back() == 'n' ? " " : "") + std::string(type) + " "; // (`return{` has no space)
			else
			{
				text = std::string(before.substr(0, old.TypeBegin)) + std::string(type) + std::string(before.substr(old.TypeBegin + old.Type.size()));
			}
		}
		Updater updater(source, options);
		text += updater.Changed(old.Root, root, 0, false);
		text += source.substr(old.Root.End);
		return text;
	}

} // namespace cluau::data
