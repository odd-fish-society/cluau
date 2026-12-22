// Fuzz targets (libFuzzer) for what reads untrusted input: the translator
// (in each of its modes; the input's first byte picks one), the formatter
// and the value files' reader and writer, and the standard library's decoders and parsers (archives,
// @std/server's request reader and WebSocket frames among them). Each
// target is this file built with CLUAU_FUZZ_TARGET set to its name (see
// CMakeLists.txt, CLUAU_FUZZ); built without it (Kiln's cluau_fuzz), the
// CLUAU_FUZZ_TARGET environment variable names the target. An error the
// input causes is fine; a crash, a hang or a sanitizer's report is a bug.
//
//   cmake -S . -B build-fuzz -DCLUAU_FUZZ=ON -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
//   cmake --build build-fuzz
//   build-fuzz/fuzz_gunzip -max_total_time=60 -max_len=4096
//
//   kiln build cluau_fuzz:linux-fuzz --tool cxx=clang++ --tool cc=clang
//   CLUAU_FUZZ_TARGET=gunzip .kiln/out/linux-fuzz/bin/cluau_fuzz -max_total_time=60 -max_len=4096

#include "cluau/cluau.h"
#include "cluau/data.h"
#include "cluau/format.h"
#include "cluau/runtime.h"

#include "Luau/Compiler.h"
#include "lua.h"
#include "lualib.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>

namespace {

	// A socket for the server's and WebSocket's readers, reading `data` (in
	// pieces of at most `step` bytes) as @std/net's would: readLine as
	// net's (a limit on the line without its break, an error past it; a
	// last line without a break; with `keep`, its break), writes dropped.
	const char* kFakeSocket = "local function Socket(data, step)\n"
							  "  local s = { remoteHost = '127.0.0.1', remotePort = 1, at = 1 }\n"
							  "  function s:read(count)\n"
							  "    if self.at > #data then return nil end\n"
							  "    local piece = string.sub(data, self.at, self.at + math.min(count or 65536, step) - 1)\n"
							  "    self.at += #piece\n"
							  "    return piece\n"
							  "  end\n"
							  "  function s:readLine(limit, keep)\n"
							  "    if self.at > #data then return nil end\n"
							  "    local nl = string.find(data, '\\n', self.at, true)\n"
							  "    local stop = nl or #data\n"
							  "    local line, ending = string.sub(data, self.at, stop), ''\n"
							  "    if nl then\n"
							  "      line, ending = string.sub(line, 1, -2), '\\n'\n"
							  "      if string.sub(line, -1) == '\\r' then line, ending = string.sub(line, 1, -2), '\\r\\n' end\n"
							  "    end\n"
							  "    if limit and limit > 0 and #line > limit then error('socket:readLine: a line longer than ' .. limit .. ' bytes') end\n"
							  "    self.at = stop + 1\n"
							  "    return if keep then line .. ending else line\n"
							  "  end\n"
							  "  function s:write(...) end\n"
							  "  function s:setDeadline(seconds) end\n"
							  "  function s:setTimeout(seconds) end\n"
							  "  function s:close() self.at = #data + 1 end\n"
							  "  return s\n"
							  "end\n";

	// The target this build runs: CLUAU_FUZZ_TARGET, from the build or
	// else from the environment.
	const std::string& TargetName()
	{
		static const std::string name = [] {
#ifdef CLUAU_FUZZ_TARGET
			return std::string(CLUAU_FUZZ_TARGET);
#else
			const char* name = std::getenv("CLUAU_FUZZ_TARGET");
			if (!name || !*name)
			{
				std::fprintf(stderr, "cluau_fuzz: set CLUAU_FUZZ_TARGET to the target to run (json, gunzip, ...)\n");
				std::exit(2);
			}
			return std::string(name);
#endif
		}();
		return name;
	}

	// The Luau each target runs: a function of the input (errors caught).
	std::string Script()
	{
		const std::string& target = TargetName();
		if (target == "tar")
			return "local tar = require('@std/tar') return function(s)\n"
				   "  local ok, archive = pcall(tar.fromString, s)\n"
				   "  if not ok then return end\n"
				   "  local listed, entries = pcall(archive.entries, archive)\n"
				   "  if not listed then return end\n"
				   "  for _, e in entries do if e.size < 1048576 and not e.directory then pcall(archive.read, archive, e.name) end end\n"
				   "end";
		// The input's first byte: how much each read of the socket gives.
		if (target == "server")
			// Requests one after another on a connection, as keep-alive reads them.
			return std::string(kFakeSocket) +
				"local server = require('@std/server') return function(s)\n"
				"  local socket = Socket(string.sub(s, 2), (string.byte(s, 1) or 0) % 64 + 1)\n"
				"  for _ = 1, 8 do\n"
				"    local ok, request, keep = pcall(server._readRequest, socket, 65536)\n"
				"    if not ok or request == nil or not keep then return end\n"
				"  end\n"
				"end";
		if (target == "websocket")
			// The frames as a server reads them, then as a client does.
			return std::string(kFakeSocket) +
				"local websocket = require('@std/websocket') return function(s)\n"
				"  for _, client in { false, true } do\n"
				"    local ws = websocket._fromSocket(Socket(string.sub(s, 2), (string.byte(s, 1) or 0) % 64 + 1))\n"
				"    ws.Client = client\n"
				"    pcall(function() for _ in ws:messages() do end end)\n"
				"  end\n"
				"end";
		if (target == "gunzip")
			return "local c = require('@std/compress') return function(s) pcall(c.gunzip, s) end";
		if (target == "inflate")
			return "local c = require('@std/compress') return function(s) pcall(c.inflate, s) pcall(c.inflate, s, { raw = true }) end";
		if (target == "zip")
			return "local zip = require('@std/zip') return function(s)\n"
				   "  local ok, archive = pcall(zip.fromString, s)\n"
				   "  if not ok then return end\n"
				   "  local listed, entries = pcall(archive.entries, archive)\n"
				   "  if not listed then return end\n"
				   "  for _, e in entries do if e.size < 1048576 then pcall(archive.read, archive, e.name) end end\n"
				   "end";
		if (target == "base64")
			return "local e = require('@std/encoding') return function(s) pcall(e.fromBase64, s) pcall(e.fromHex, s) end";
		if (target == "json")
			return "local j = require('@std/json') return function(s) local ok, v = pcall(j.decode, s) if ok then pcall(j.encode, v) end end";
		if (target == "csv")
			return "local c = require('@std/csv') return function(s) pcall(c.parse, s) pcall(c.records, s) end";
		if (target == "toml")
			return "local t = require('@std/toml') return function(s) local ok, v = pcall(t.decode, s) if ok then pcall(t.encode, v) end end";
		if (target == "minisig")
			// The input as a signature, and as a public key (a release's
			// SHA256SUMS.minisig comes from the network).
			return "local r = require('@std/_release') return function(s)\n"
				   "  pcall(r.verify, s, 'data', { 'RWQBAgMEBQYHCAOhB7/zzhC+HXDdGOdLwJln5NYwm6UNXx3chmQSVTG4' })\n"
				   "  pcall(r.verify, 'untrusted comment: x\\nRUQBAgMEBQYHCA==\\ntrusted comment: x\\nAA==\\n', s, { s })\n"
				   "end";
		if (target == "yaml")
			return "local y = require('@std/yaml') return function(s) local ok, v = pcall(y.decodeAll, s) if ok then pcall(y.encode, v) end end";
		if (target == "regex")
			return "local r = require('@std/regex') return function(s)\n"
				   "  local cut = string.find(s, '\\n', 1, true) or #s + 1\n"
				   "  local ok, re = pcall(r.compile, string.sub(s, 1, cut - 1), 'i')\n"
				   "  if not ok then return end\n"
				   "  local subject = string.sub(s, cut + 1)\n"
				   "  pcall(function() for m in re:matches(subject) do end end)\n"
				   "  pcall(re.replace, re, subject, '[$0]')\n"
				   "  pcall(re.split, re, subject)\n"
				   "end";
		return std::string();
	}

	struct Target
	{
		std::unique_ptr<cluau::runtime::Runtime> Runtime;
		int Function = 0;
	};

	Target& Load()
	{
		static Target target = [] {
			Target t;
			cluau::runtime::Options options;
			options.Native = false;
			t.Runtime = std::make_unique<cluau::runtime::Runtime>(options);
			const std::string source = Script();
			if (source.empty())
			{
				std::fprintf(stderr, "fuzz: there is no target named '%s'\n", TargetName().c_str());
				std::exit(2);
			}
			lua_State* L = t.Runtime->State();
			const std::string bytecode = Luau::compile(source);
			if (luau_load(L, "=fuzz", bytecode.data(), bytecode.size(), 0) != 0 || lua_pcall(L, 0, 1, 0) != 0)
			{
				std::fprintf(stderr, "fuzz: the target's script failed: %s\n", lua_tostring(L, -1));
				std::abort();
			}
			t.Function = lua_ref(L, -1);
			lua_pop(L, 1);
			return t;
		}();
		return target;
	}

	// A host's profile with every hook (a game engine's, say): attributes
	// on fields, renamed field types, signals as members, inheritance, a
	// class line of its own.
	const cluau::ClassProfile& HostProfile()
	{
		static const cluau::ClassProfile profile = [] {
			cluau::ClassProfile p;
			p.TableInit = "{ Properties = {}, Fields = {} }";
			p.BaseMembers = "Entity: Entity, ";
			p.Inheritance = true;
			p.LowerField = [](const cluau::ClassField& f, const std::string& cls, std::string& error) -> std::string {
				if (f.Name == "Refused")
					error = "a field this host refuses";
				const bool exported = std::find(f.Attributes.begin(), f.Attributes.end(), "export") != f.Attributes.end();
				if (f.Default.empty())
					return std::string();
				return exported ? cls + ".Properties." + f.Name + " = { type = \"" + f.Type + "\", default = " + f.Default + " }"
								: cls + ".Fields." + f.Name + " = " + f.Default;
			};
			p.FieldType = [](const cluau::ClassField& f) { return f.Type.rfind("Ref<", 0) == 0 ? std::string("string") : f.Type; };
			p.SignalType = [](const cluau::ClassSignal& s) { return "Signal<(" + s.Params + ")>"; };
			p.Header = [](const cluau::ClassInfo& info, const cluau::ClassMembers& members) {
				cluau::ClassHeader h;
				h.TableInit = "{ Base = " + (info.Base.empty() ? std::string("nil") : info.Base) + " }";
				h.Types = "export type $Class = { " + members.Fields + "}";
				for (const cluau::ClassMembers::Method& m : members.Methods)
					h.Types += " & { " + m.Name + ": " + m.Generics + "(self: $Class" + m.ParamTypes + ") -> " + m.ReturnType + " }";
				return h;
			};
			return p;
		}();
		return profile;
	}

	size_t LineBreaks(const std::string& text) { return (size_t)std::count(text.begin(), text.end(), '\n'); }

	// What the translator promises for any input: every line of the
	// output is the same line of the source, and the map converts
	// positions within their line.
	void CheckTranslation(const std::string& input, const cluau::TranslateResult& r)
	{
		if (LineBreaks(r.Luau) != LineBreaks(input))
		{
			std::fprintf(stderr, "fuzz: the translation has %zu line breaks, the source %zu\n", LineBreaks(r.Luau), LineBreaks(input));
			std::abort();
		}
		// Every so many bytes of the source, and its end.
		const size_t step = 1 + input.size() / 64;
		int line = 0, col = 0;
		for (size_t i = 0; i <= input.size(); i++)
		{
			if (i % step == 0 || i == input.size())
			{
				const cluau::Position luau = r.Map.ToLuau({ line, col });
				const cluau::Position back = r.Map.FromLuau(luau);
				if (luau.Line != line || back.Line != line || luau.Col < 0 || back.Col < 0)
				{
					std::fprintf(stderr, "fuzz: %d:%d maps to %d:%d and back to %d:%d\n", line, col, luau.Line, luau.Col, back.Line, back.Col);
					std::abort();
				}
			}
			if (i < input.size() && input[i] == '\n')
			{
				line++;
				col = 0;
			}
			else
				col++;
		}
	}

	// The translator in the mode the input's first byte picks: a host's
	// class file (the generic profile, a host's own, a manifest), a script,
	// the REPL's input read line by line (as its check for an unfinished
	// input does), or the formatter.
	void FuzzTranslate(const std::string& all)
	{
		if (all.empty())
			return;
		const std::string input = all.substr(1);
		cluau::TranslateOptions options;
		switch ((unsigned char)all[0] % 6)
		{
		case 0: break;
		case 1:
			options.Script = true;
			options.Profile = &cluau::ScriptProfile();
			break;
		case 2:
		{
			// Each line joins the input until it is no longer unfinished.
			options.Script = true;
			options.Repl = true;
			options.Profile = &cluau::ScriptProfile();
			std::string pending;
			for (size_t from = 0; from < input.size();)
			{
				size_t end = input.find('\n', from);
				end = end == std::string::npos ? input.size() : end + 1;
				pending.append(input, from, end - from);
				from = end;
				const cluau::TranslateResult r = cluau::Translate(pending, options);
				CheckTranslation(pending, r);
				if (!r.Unfinished)
					pending.clear();
			}
			return;
		}
		case 3: options.Manifest = true; break;
		case 4: options.Profile = &HostProfile(); break;
		default:
		{
			// Formatting the formatted text changes nothing, and a script
			// that translates still does once formatted.
			const cluau::FormatResult once = cluau::Format(input);
			if (once.HasErrors())
				return;
			const cluau::FormatResult twice = cluau::Format(once.Text);
			if (twice.HasErrors() || twice.Text != once.Text)
			{
				std::fprintf(stderr, "fuzz: formatting the formatted text changes it again%s\n", twice.HasErrors() ? " (an error)" : "");
				std::abort();
			}
			cluau::TranslateOptions script;
			script.Script = true;
			script.Profile = &cluau::ScriptProfile();
			if (!cluau::Translate(input, script).HasErrors() && cluau::Translate(once.Text, script).HasErrors())
			{
				std::fprintf(stderr, "fuzz: the formatted script does not translate\n");
				std::abort();
			}
			return;
		}
		}
		CheckTranslation(input, cluau::Translate(input, options));
	}

	// A value file changed to hold another one's values (the input's two
	// parts, around a zero byte) holds exactly those, a file changed to hold
	// its own stays as it is, and so does one written anew.
	void FuzzData(const std::string& input)
	{
		const size_t cut = std::min(input.find('\0'), input.size());
		const std::string source = input.substr(0, cut);
		const cluau::data::Document a = cluau::data::Parse(source);
		const cluau::data::Document b = cluau::data::Parse(cut < input.size() ? input.substr(cut + 1) : std::string());
		const auto demand = [](bool holds, const char* what) {
			if (holds)
				return;
			std::fprintf(stderr, "fuzz: %s\n", what);
			std::abort();
		};
		if (a.HasErrors())
			return;
		demand(cluau::data::Update(source, a.Type, a.Root) == source, "a file changed to hold its own values is another text");
		demand(cluau::data::Parse(cluau::data::Write(a.Type, a.Root)).Root == a.Root, "a file written anew holds other values");
		if (b.HasErrors())
			return;
		const cluau::data::Document c = cluau::data::Parse(cluau::data::Update(source, b.Type, b.Root));
		demand(!c.HasErrors() && c.Type == b.Type && c.Root == b.Root, "a changed file does not hold the values asked for");
	}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	const std::string input(reinterpret_cast<const char*>(data), size);
	const std::string& target = TargetName();
	if (target == "translate")
	{
		FuzzTranslate(input);
		return 0;
	}
	if (target == "data")
	{
		FuzzData(input);
		return 0;
	}
	Target& t = Load();
	if (!t.Function)
		return 0;
	lua_State* L = t.Runtime->State();
	lua_getref(L, t.Function);
	lua_pushlstring(L, input.data(), input.size());
	if (lua_pcall(L, 1, 0, 0) != 0)
		lua_pop(L, 1);
	lua_gc(L, LUA_GCCOLLECT, 0);
	return 0;
}
