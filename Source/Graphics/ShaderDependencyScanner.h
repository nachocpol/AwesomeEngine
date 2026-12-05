#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace Graphics
{
	// Textual #include scanner used to decide if a compiled blob is older than its sources.
	// It ignores #if blocks (it can only over-rebuild) and can't follow "#include MACRO".
	class ShaderDependencyScanner
	{
	public:
		ShaderDependencyScanner(const std::vector<std::string>& includeRoots);

		// Newest write time of the source and everything it includes. False if the source does not exist.
		bool GetNewestWriteTime(const std::string& sourcePath, uint64_t& outTime);
		// True if the blob is missing or older than the source or any of its includes.
		bool IsBlobStale(const std::string& sourcePath, const std::string& blobPath);

	private:
		bool ResolveInclude(const std::string& includerPath, const std::string& includeName, std::string& outPath);
		// Resolved paths of the files directly included by path. Cached per file.
		const std::vector<std::string>& GetDirectIncludes(const std::string& path);
		void GatherNewestWriteTime(const std::string& path, std::vector<std::string>& visited, uint64_t& inOutTime);

		std::vector<std::string> m_IncludeRoots;
		std::map<std::string, std::vector<std::string>> m_IncludeCache;
	};
}
