// The standard modules written in cluau (src/runtime/std/<name>.cluau), from
// the table the build embeds them in (cluau_std.embed.h: Kiln's embed rule,
// or cmake/embed.cmake in the CMake build).
#include "Std.h"

#include "cluau_std.embed.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <string>
#include <vector>

namespace cluau::runtime::detail {

	namespace {

		bool NameStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
		bool NamePart(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

		// The functions a module declares at its top level: a line that
		// starts `function Name(` or `function Name<`.
		std::vector<std::string> TopLevelFunctions(const std::string& text)
		{
			std::vector<std::string> names;
			const std::string keyword = "function ";
			for (size_t line = 0; line < text.size();)
			{
				if (text.compare(line, keyword.size(), keyword) == 0 && line + keyword.size() < text.size() &&
					NameStart(text[line + keyword.size()]))
				{
					size_t end = line + keyword.size();
					while (end < text.size() && NamePart(text[end]))
						end++;
					size_t after = end;
					while (after < text.size() && (text[after] == ' ' || text[after] == '\t'))
						after++;
					if (after < text.size() && (text[after] == '(' || text[after] == '<'))
					{
						std::string name = text.substr(line + keyword.size(), end - line - keyword.size());
						if (std::find(names.begin(), names.end(), name) == names.end())
							names.push_back(name);
					}
				}
				const size_t next = text.find('\n', line);
				if (next == std::string::npos)
					break;
				line = next + 1;
			}
			return names;
		}

	} // namespace

	const std::map<std::string, std::string>& StdSources()
	{
		static const std::map<std::string, std::string> sources = [] {
			std::map<std::string, std::string> out;
			for (std::size_t i = 0; i < cluau_std_count; i++)
			{
				const KilnEmbeddedFile& file = cluau_std_files[i];
				std::string name = file.name;
				name = name.substr(0, name.find('.'));
				std::string text(reinterpret_cast<const char*>(file.data), file.size);
				// A function a module declares at its top level (`function
				// Name(...)`) is the module's own: each is declared a local
				// on the first line, so that the declaration assigns that
				// local rather than a global the script and the other
				// modules would see (and could replace), while the module's
				// functions can still call those declared after them. The
				// first line keeps its number, so errors point at the
				// module's own lines.
				const std::vector<std::string> functions = TopLevelFunctions(text);
				if (!functions.empty())
				{
					std::string declared = "local ";
					for (size_t f = 0; f < functions.size(); f++)
						declared += (f ? ", " : "") + functions[f];
					text = declared + "; " + text;
				}
				out.emplace(std::move(name), std::move(text));
			}
			return out;
		}();
		return sources;
	}

} // namespace cluau::runtime::detail
