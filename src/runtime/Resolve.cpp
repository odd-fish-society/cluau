#include "Resolve.h"

#include <cstdlib>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace cluau::runtime::detail {

	std::filesystem::path PathOf(std::string_view utf8)
	{
#if defined(__cpp_char8_t)
		return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
#else
		return std::filesystem::u8path(utf8.begin(), utf8.end());
#endif
	}

	std::string Utf8Text(const std::filesystem::path& path)
	{
		const auto u = path.u8string();
		return std::string(u.begin(), u.end());
	}

	namespace {

		bool StartsWith(const std::string& s, const char* prefix) { return s.rfind(prefix, 0) == 0; }

		bool IsFile(const fs::path& p)
		{
			std::error_code ec;
			return fs::is_regular_file(p, ec);
		}

		bool Candidate(const fs::path& base, fs::path& found)
		{
			// The name as given only when it names a module: `require` loads
			// code, never another kind of file.
			const fs::path extension = base.extension();
			const fs::path candidates[] = {
				extension == ".cluau" || extension == ".luau" ? base : fs::path(),
				fs::path(base).concat(".cluau"),
				fs::path(base).concat(".luau"),
				base / "init.cluau",
				base / "init.luau",
			};
			for (const fs::path& c : candidates)
				if (!c.empty() && IsFile(c))
				{
					found = c;
					return true;
				}
			return false;
		}

		// Whether packages may be loaded from a cluau_modules directory: on
		// Linux and macOS, it (and a link by its name) belongs to the user
		// running cluau or to root (under sudo, also to the user who ran
		// it), and no one else may write in it. Another user's cluau_modules,
		// in a shared directory such as /tmp above a script, is passed over.
		// (Windows keeps a user's temporary directory to the user.)
		bool TrustedModules(const fs::path& modules)
		{
#ifdef _WIN32
			(void)modules;
			return true;
#else
			struct stat link = {}, dir = {};
			if (lstat(modules.c_str(), &link) != 0 || stat(modules.c_str(), &dir) != 0)
				return false;
			const uid_t me = geteuid();
			auto trusted = [me](uid_t owner) {
				if (owner == me || owner == 0)
					return true;
				const char* sudo = me == 0 ? std::getenv("SUDO_UID") : nullptr;
				return sudo && *sudo && std::strtoul(sudo, nullptr, 10) == (unsigned long)owner;
			};
			return trusted(link.st_uid) && trusted(dir.st_uid) && (dir.st_mode & S_IWOTH) == 0;
#endif
		}

	} // namespace

	fs::path ResolveRequire(const std::string& name, const fs::path& fromDir, const fs::path& mainDir, const std::vector<fs::path>& searchDirs,
		std::vector<fs::path>* looked)
	{
		std::vector<fs::path> bases;
		const fs::path asPath = detail::PathOf(name);
		if (StartsWith(name, "./") || StartsWith(name, "../") || name == "." || name == "..")
			bases.push_back(fromDir / asPath);
		else if (asPath.is_absolute())
			bases.push_back(asPath);
		else
		{
			bases.push_back(mainDir / asPath);
			// Packages: the nearest cluau_modules directory up from the
			// requiring file (a package's own dependencies sit beside it),
			// passing over another user's (TrustedModules); none further up.
			std::error_code ec;
			for (fs::path dir = fromDir.lexically_normal(); !dir.empty(); dir = dir.parent_path())
			{
				const fs::path modules = dir / "cluau_modules";
				if (fs::is_directory(modules, ec) && TrustedModules(modules))
				{
					bases.push_back(modules / asPath);
					break;
				}
				if (dir == dir.parent_path())
					break;
			}
			for (const fs::path& dir : searchDirs)
				bases.push_back(dir / asPath);
		}
		for (fs::path& base : bases)
		{
			base = base.lexically_normal();
			fs::path found;
			if (Candidate(base, found))
				return found;
		}
		if (looked)
			*looked = std::move(bases);
		return {};
	}

	std::string PathText(const fs::path& path)
	{
		const auto u = path.generic_u8string();
		return std::string(u.begin(), u.end());
	}

	std::string ModuleKey(const fs::path& path)
	{
		std::error_code ec;
		const fs::path canonical = fs::weakly_canonical(path, ec);
		return PathText(ec ? path : canonical);
	}

	bool IsLuauFile(const fs::path& path)
	{
		const fs::path ext = path.extension();
		return ext == ".luau" || ext == ".lua";
	}

} // namespace cluau::runtime::detail
