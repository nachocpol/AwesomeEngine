#pragma once

#include "Graphics/GraphicsTypes.h"
#include "Graphics/ShaderAnnotationParser.h"

#include <string>
#include <vector>

struct IDxcCompiler3;
struct IDxcUtils;
struct IDxcIncludeHandler;

namespace Graphics
{
	enum class ShaderOptLevel { Od, O0, O1, O2, O3 };

	const char* ToString(ShaderOptLevel level);
	// Accepts "Od", "O0".."O3". Returns false (and leaves outLevel untouched) on anything else.
	bool FromString(const char* str, ShaderOptLevel& outLevel);

	// Everything that changes the compiled output apart from the source, entry and defines. Part of the blob hash.
	struct ShaderCompileSettings
	{
		ShaderOptLevel OptLevel = ShaderOptLevel::O3;
		uint32_t ShaderModelMajor = 6;
		uint32_t ShaderModelMinor = 0;
	};

	struct ShaderCompileResult
	{
		bool Success = false;
		std::vector<uint8_t> Bytecode;
		std::vector<uint8_t> Pdb;
		std::string Log;
		float CompileTimeMs = 0.0f;
	};

	class ShaderCompiler
	{
	public:
		~ShaderCompiler();

		// includeRoots are real directories passed to DXC as -I.
		bool Initialize(const std::vector<std::string>& includeRoots);
		void Release();

		// sourcePath is a real path. blobName is used to name the PDB.
		ShaderCompileResult Compile(const std::string& sourcePath, const ShaderAnnotation& annotation, const ShaderCompileSettings& settings, const std::string& blobName);

		uint32_t GetSettingsHash(const ShaderCompileSettings& settings) const;
		// "<file>_<entry>_<hash>", without extension.
		std::string GetBlobName(const std::string& sourcePath, const std::string& entryPoint, const ShaderCompileSettings& settings) const;
		// DXC version and commit, valid after Initialize.
		const std::string& GetVersion() const;

		// Writes <blobName>.dxil and <blobName>.pdb, each through a .tmp file and a rename.
		static bool WriteBlob(const std::string& outputDir, const std::string& blobName, const ShaderCompileResult& result);
		static bool ReadBlob(const std::string& path, std::vector<uint8_t>& outBytecode);

	private:
		// Every DXC argument that depends on the settings. Used by both Compile and GetSettingsHash.
		static void BuildSettingsArgs(const ShaderCompileSettings& settings, std::vector<std::wstring>& outArgs);
		static std::string GetProfile(ShaderType stage, const ShaderCompileSettings& settings);

		IDxcCompiler3* m_Compiler = nullptr;
		IDxcUtils* m_Utils = nullptr;
		IDxcIncludeHandler* m_IncludeHandler = nullptr;
		std::vector<std::wstring> m_IncludeRoots;
		std::string m_Version;
	};
}
