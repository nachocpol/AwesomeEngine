#pragma once

#include "Graphics/GraphicsInterface.h"
#include "Graphics/ShaderCompiler.h"
#include "Graphics/ShaderDependencyScanner.h"

#include <deque>
#include <string>
#include <vector>

namespace Graphics
{
	// What to do when a blob is older than its source. A missing blob is always compiled.
	enum class ShaderStalePolicy { None, Warn, Recompile };

	const char* ToString(ShaderStalePolicy policy);
	// Accepts "None", "Warn", "Recompile", ignoring case. Returns false on anything else.
	bool FromString(const char* str, ShaderStalePolicy& outPolicy);

	struct ShaderLibrarySettings
	{
		ShaderCompileSettings Compile;
		ShaderStalePolicy StalePolicy = ShaderStalePolicy::Recompile;
		// Folder holding the .dxil/.pdb blobs. Can be a file device path, like "shaderbin:".
		std::string OutputDir;
	};

	enum class ShaderOrigin { Blob, Compiled };
	enum class ShaderStatus { Ok, Stale, Warnings, Error };

	const char* ToString(ShaderOrigin origin);
	const char* ToString(ShaderStatus status);

	struct ShaderEntry
	{
		ShaderDescription Desc;
		ShaderAnnotation Annotation;
		std::string SourcePath; // Resolved path, empty if the source could not be found
		std::string BlobName;
		ShaderCompileSettings Settings;
		ShaderOrigin Origin = ShaderOrigin::Blob;
		ShaderStatus Status = ShaderStatus::Ok;
		std::vector<uint8_t> Bytecode;
		std::string Log;
		float LoadTimeMs = 0.0f;
	};

	// Loads shader blobs written by shaderc, compiling (and writing back) the missing or stale ones.
	class ShaderLibrary
	{
	public:
		ShaderLibrary();

		bool Initialize(const ShaderLibrarySettings& settings);
		bool IsInitialized() const;

		// Returns the entry for the shader, loading it on first use. Its Bytecode is empty if it failed to load.
		const ShaderEntry* GetOrLoad(const ShaderDescription& desc);
		// Always recompiles and writes the blob. On failure the entry keeps its previous bytecode.
		bool Reload(size_t index);
		// Index of the entry for this shader, or -1 if it was never loaded.
		int FindEntry(const ShaderDescription& desc) const;
		const std::deque<ShaderEntry>& GetEntries() const;

	private:
		bool ResolveAnnotation(ShaderEntry& entry);
		bool LoadBlob(ShaderEntry& entry);
		bool CompileAndWrite(ShaderEntry& entry);
		std::string GetBlobPath(const ShaderEntry& entry) const;

		ShaderLibrarySettings m_Settings;
		std::string m_OutputDir;
		std::vector<std::string> m_IncludeRoots;
		ShaderCompiler m_Compiler;
		ShaderDependencyScanner m_Scanner;
		bool m_Initialized;
		// A deque so bytecode pointers handed out stay valid while new entries are added
		std::deque<ShaderEntry> m_Entries;
	};
}
