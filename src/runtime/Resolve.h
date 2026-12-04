#pragma once

// Where `require(name)` finds a file: shared by the runtime (which loads it)
// and the checker (which type-checks it), so both read the same module.

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace cluau::runtime::detail {

	// The file `require(name)` names, or an empty path. "./x" and "../x"
	// resolve from `fromDir` (the requiring file's directory), an absolute
	// path is itself, and a bare name is looked for in `mainDir` (the main
	// script's directory), then in the nearest cluau_modules directory from
	// `fromDir` up (packages; on Linux and macOS, passing over one that is
	// not the user's or root's, or that others may write in), then in each
	// of `searchDirs`. For each, the name
	// itself (when it has an extension), `.cluau`, `.luau`, `/init.cluau` and
	// `/init.luau` are tried. `looked` gets the bases tried (for an error).
	std::filesystem::path ResolveRequire(const std::string& name, const std::filesystem::path& fromDir, const std::filesystem::path& mainDir,
		const std::vector<std::filesystem::path>& searchDirs, std::vector<std::filesystem::path>* looked = nullptr);

	// The path a UTF-8 text names, and a path's text as UTF-8: the same in
	// C++17 and C++20 (where `u8path` is deprecated and `u8string` returns
	// std::u8string).
	std::filesystem::path PathOf(std::string_view utf8);
	std::string Utf8Text(const std::filesystem::path& path);

	// A path's text with `/` separators on every platform.
	std::string PathText(const std::filesystem::path& path);

	// A file's identity: its canonical path's text (the path itself when it
	// cannot be made canonical).
	std::string ModuleKey(const std::filesystem::path& path);

	// True for a .luau / .lua file (run and checked as Luau, untranslated).
	bool IsLuauFile(const std::filesystem::path& path);

} // namespace cluau::runtime::detail
