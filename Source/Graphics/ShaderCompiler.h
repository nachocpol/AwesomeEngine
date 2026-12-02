#pragma once

#include "GraphicsTypes.h"

#include <stdint.h>
#include <string>
#include <vector>

namespace Graphics
{
	struct ShaderDescription;

	enum class ShaderOptLevel : uint8_t
	{
		Optimized = 0,	// -O3 + PDB (default)
		Debug,			// -Od + PDB
		O0,
		O1,
		O2,
		Count
	};

	const char* ToString(ShaderOptLevel level);

	// Identifies a single compiled shader permutation.
	struct ShaderKey
	{
		std::string VirtualPath;			// e.g. "shadersrc:terrain/terrain.hlsl"
		std::string EntryPoint;
		ShaderType Stage = ShaderType::Invalid;
		std::string Profile;				// e.g. "vs_6_0"
		std::vector<std::string> Defines;	// "NAME" or "NAME=VALUE"
		ShaderOptLevel OptLevel = ShaderOptLevel::Optimized;

		bool operator==(const ShaderKey& other) const;
		bool operator!=(const ShaderKey& other) const { return !(*this == other); }
	};

	struct CompileResult
	{
		bool Success = false;
		uint64_t Hash = 0;					// Key + DXC version + final args
		std::vector<uint8_t> Dxil;
		std::vector<uint8_t> Pdb;
		std::string PdbName;				// "<hash>.pdb", embedded in the DXIL
		std::string Log;					// Errors and warnings
		std::vector<std::string> Dependencies;	// Absolute paths, main file first
		float CompileTimeMs = 0.0f;
	};

	// DXC wrapper shared by the runtime and shaderc. Thread safe: each thread
	// gets its own compiler instances.
	class ShaderCompiler
	{
	public:
		static const uint32_t k_ShaderModelMajor = 6;
		static const uint32_t k_ShaderModelMinor = 0;

		// Opt level used for keys built from a ShaderDescription. Starts as
		// Optimized, or Debug when the process is launched with -shader-debug.
		static ShaderOptLevel GetDefaultOptLevel();
		static void SetDefaultOptLevel(ShaderOptLevel level);

		static std::string GetProfile(ShaderType stage);
		static ShaderKey MakeKey(const ShaderDescription& desc);
		static ShaderKey MakeKey(const ShaderDescription& desc, ShaderOptLevel optLevel);

		// Version of the loaded dxcompiler.dll, e.g. "1.8.2505 (commit 3 abcdef)".
		static const std::string& GetCompilerVersion();

		// Compiles the key. The virtual path is resolved through the file system
		// and every "shadersrc" root is added as an include directory.
		static CompileResult Compile(const ShaderKey& key);

		// Hash of the key and the final DXC argument list, without compiling.
		static uint64_t ComputeHash(const ShaderKey& key);
	};
}
