#include "Graphics/ShaderDependencyScanner.h"

#include <Windows.h>

#include <algorithm>
#include <fstream>

namespace Graphics
{
	static bool GetWriteTime(const std::string& path, uint64_t& outTime)
	{
		WIN32_FILE_ATTRIBUTE_DATA data = {};
		if (!GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &data) || (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
		{
			return false;
		}
		outTime = ((uint64_t)data.ftLastWriteTime.dwHighDateTime << 32) | data.ftLastWriteTime.dwLowDateTime;
		return true;
	}

	// Absolute, lower case and with backslashes, so one file always maps to one key
	static std::string NormalizePath(const std::string& path)
	{
		char fullPath[MAX_PATH];
		DWORD length = GetFullPathNameA(path.c_str(), MAX_PATH, fullPath, nullptr);
		std::string result = (length > 0 && length < MAX_PATH) ? std::string(fullPath, length) : path;
		std::replace(result.begin(), result.end(), '/', '\\');
		std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) { return (char)tolower(c); });
		return result;
	}

	static std::string GetDirectory(const std::string& path)
	{
		size_t slash = path.find_last_of("/\\");
		return (slash == std::string::npos) ? std::string() : path.substr(0, slash + 1);
	}

	ShaderDependencyScanner::ShaderDependencyScanner(const std::vector<std::string>& includeRoots)
		: m_IncludeRoots(includeRoots)
	{
	}

	bool ShaderDependencyScanner::GetNewestWriteTime(const std::string& sourcePath, uint64_t& outTime)
	{
		std::string path = NormalizePath(sourcePath);
		uint64_t time = 0;
		if (!GetWriteTime(path, time))
		{
			return false;
		}

		std::vector<std::string> visited;
		GatherNewestWriteTime(path, visited, time);
		outTime = time;
		return true;
	}

	bool ShaderDependencyScanner::IsBlobStale(const std::string& sourcePath, const std::string& blobPath)
	{
		uint64_t blobTime = 0;
		if (!GetWriteTime(blobPath, blobTime))
		{
			return true;
		}

		// A missing source can't be rebuilt, so it doesn't make the blob stale
		uint64_t sourceTime = 0;
		if (!GetNewestWriteTime(sourcePath, sourceTime))
		{
			return false;
		}
		return sourceTime > blobTime;
	}

	bool ShaderDependencyScanner::ResolveInclude(const std::string& includerPath, const std::string& includeName, std::string& outPath)
	{
		// Same order as DXC: the includer's directory first, then the include roots
		std::vector<std::string> candidates;
		candidates.push_back(GetDirectory(includerPath) + includeName);
		for (const std::string& root : m_IncludeRoots)
		{
			std::string candidate = root;
			if (!candidate.empty() && candidate.back() != '/' && candidate.back() != '\\')
			{
				candidate += "\\";
			}
			candidates.push_back(candidate + includeName);
		}

		for (const std::string& candidate : candidates)
		{
			uint64_t unused = 0;
			if (GetWriteTime(candidate, unused))
			{
				outPath = NormalizePath(candidate);
				return true;
			}
		}
		return false;
	}

	const std::vector<std::string>& ShaderDependencyScanner::GetDirectIncludes(const std::string& path)
	{
		auto cached = m_IncludeCache.find(path);
		if (cached != m_IncludeCache.end())
		{
			return cached->second;
		}

		std::vector<std::string>& includes = m_IncludeCache[path];
		std::ifstream file(path);
		std::string line;
		while (std::getline(file, line))
		{
			// Matches: optional spaces, '#', optional spaces, "include", then "name" or <name>
			size_t pos = line.find_first_not_of(" \t");
			if (pos == std::string::npos || line[pos] != '#')
			{
				continue;
			}
			pos = line.find_first_not_of(" \t", pos + 1);
			if (pos == std::string::npos || line.compare(pos, 7, "include") != 0)
			{
				continue;
			}
			pos = line.find_first_not_of(" \t", pos + 7);
			if (pos == std::string::npos || (line[pos] != '"' && line[pos] != '<'))
			{
				continue;
			}
			char closing = (line[pos] == '"') ? '"' : '>';
			size_t end = line.find(closing, pos + 1);
			if (end == std::string::npos)
			{
				continue;
			}

			// Unresolved includes are skipped, the compiler reports them
			std::string resolved;
			if (ResolveInclude(path, line.substr(pos + 1, end - pos - 1), resolved))
			{
				includes.push_back(resolved);
			}
		}
		return includes;
	}

	void ShaderDependencyScanner::GatherNewestWriteTime(const std::string& path, std::vector<std::string>& visited, uint64_t& inOutTime)
	{
		if (std::find(visited.begin(), visited.end(), path) != visited.end())
		{
			return;
		}
		visited.push_back(path);

		uint64_t time = 0;
		if (GetWriteTime(path, time) && time > inOutTime)
		{
			inOutTime = time;
		}

		// std::map nodes don't move, so this reference survives the cache growing while recursing
		const std::vector<std::string>& includes = GetDirectIncludes(path);
		for (const std::string& include : includes)
		{
			GatherNewestWriteTime(include, visited, inOutTime);
		}
	}
}
