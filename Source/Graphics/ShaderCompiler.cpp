#include "Graphics/ShaderCompiler.h"

#include <Windows.h>
#include <wrl/client.h>
#include "dxcapi.h"

#include <chrono>
#include <cstring>
#include <fstream>

using Microsoft::WRL::ComPtr;

namespace Graphics
{
	static const char* k_HashSalt = "fireline-shader-v1";

	static std::wstring ToWide(const std::string& str)
	{
		if (str.empty())
		{
			return std::wstring();
		}
		int size = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.size(), nullptr, 0);
		std::wstring result(size, L'\0');
		MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.size(), &result[0], size);
		return result;
	}

	static std::string ToNarrow(const std::wstring& str)
	{
		if (str.empty())
		{
			return std::string();
		}
		int size = WideCharToMultiByte(CP_UTF8, 0, str.c_str(), (int)str.size(), nullptr, 0, nullptr, nullptr);
		std::string result(size, '\0');
		WideCharToMultiByte(CP_UTF8, 0, str.c_str(), (int)str.size(), &result[0], size, nullptr, nullptr);
		return result;
	}

	// FNV-1a 64-bit, written out so the result is the same everywhere
	static uint64_t Fnv1a64(const std::string& str)
	{
		uint64_t hash = 14695981039346656037ull;
		for (unsigned char c : str)
		{
			hash ^= c;
			hash *= 1099511628211ull;
		}
		return hash;
	}

	static bool CreateDirectories(const std::string& path)
	{
		// Create every level, ignoring the ones that already exist
		for (size_t i = 0; i <= path.size(); ++i)
		{
			if (i == path.size() || path[i] == '/' || path[i] == '\\')
			{
				std::string sub = path.substr(0, i);
				if (sub.empty() || sub.back() == ':' || sub == "." || sub == "..")
				{
					continue;
				}
				if (!CreateDirectoryA(sub.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
				{
					return false;
				}
			}
		}
		return true;
	}

	static bool WriteFileAtomic(const std::string& path, const std::vector<uint8_t>& data)
	{
		std::string tmpPath = path + ".tmp";
		{
			std::ofstream file(tmpPath, std::ios::binary | std::ios::trunc);
			if (!file.is_open())
			{
				return false;
			}
			if (!data.empty())
			{
				file.write((const char*)data.data(), data.size());
			}
			if (!file.good())
			{
				return false;
			}
		}
		if (!MoveFileExA(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
		{
			DeleteFileA(tmpPath.c_str());
			return false;
		}
		return true;
	}

	const char* ToString(ShaderOptLevel level)
	{
		switch (level)
		{
			case ShaderOptLevel::Od: return "Od";
			case ShaderOptLevel::O0: return "O0";
			case ShaderOptLevel::O1: return "O1";
			case ShaderOptLevel::O2: return "O2";
			case ShaderOptLevel::O3: return "O3";
		}
		return "Unknown";
	}

	bool FromString(const char* str, ShaderOptLevel& outLevel)
	{
		const ShaderOptLevel levels[] = { ShaderOptLevel::Od, ShaderOptLevel::O0, ShaderOptLevel::O1, ShaderOptLevel::O2, ShaderOptLevel::O3 };
		for (ShaderOptLevel level : levels)
		{
			if (str && strcmp(str, ToString(level)) == 0)
			{
				outLevel = level;
				return true;
			}
		}
		return false;
	}

	ShaderCompiler::~ShaderCompiler()
	{
		Release();
	}

	bool ShaderCompiler::Initialize(const std::vector<std::string>& includeRoots)
	{
		Release();

		if (FAILED(DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&m_Compiler))) ||
			FAILED(DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(&m_Utils))) ||
			FAILED(m_Utils->CreateDefaultIncludeHandler(&m_IncludeHandler)))
		{
			Release();
			return false;
		}

		for (const std::string& root : includeRoots)
		{
			m_IncludeRoots.push_back(ToWide(root));
		}

		m_Version = "unknown";
		ComPtr<IDxcVersionInfo> versionInfo;
		if (SUCCEEDED(m_Compiler->QueryInterface(IID_PPV_ARGS(&versionInfo))))
		{
			UINT32 major = 0;
			UINT32 minor = 0;
			versionInfo->GetVersion(&major, &minor);
			m_Version = std::to_string(major) + "." + std::to_string(minor);
		}
		ComPtr<IDxcVersionInfo2> versionInfo2;
		if (SUCCEEDED(m_Compiler->QueryInterface(IID_PPV_ARGS(&versionInfo2))))
		{
			UINT32 commitCount = 0;
			char* commitHash = nullptr;
			if (SUCCEEDED(versionInfo2->GetCommitInfo(&commitCount, &commitHash)))
			{
				m_Version += " " + std::to_string(commitCount) + " " + (commitHash ? commitHash : "");
				CoTaskMemFree(commitHash);
			}
		}

		return true;
	}

	void ShaderCompiler::Release()
	{
		if (m_IncludeHandler)
		{
			m_IncludeHandler->Release();
			m_IncludeHandler = nullptr;
		}
		if (m_Utils)
		{
			m_Utils->Release();
			m_Utils = nullptr;
		}
		if (m_Compiler)
		{
			m_Compiler->Release();
			m_Compiler = nullptr;
		}
		m_IncludeRoots.clear();
		m_Version.clear();
	}

	ShaderCompileResult ShaderCompiler::Compile(const std::string& sourcePath, const ShaderAnnotation& annotation, const ShaderCompileSettings& settings, const std::string& blobName)
	{
		ShaderCompileResult result;
		auto startTime = std::chrono::high_resolution_clock::now();

		if (!m_Compiler)
		{
			result.Log = "Shader compiler is not initialized";
			return result;
		}

		std::wstring wideSourcePath = ToWide(sourcePath);
		ComPtr<IDxcBlobEncoding> sourceBlob;
		if (FAILED(m_Utils->LoadFile(wideSourcePath.c_str(), nullptr, &sourceBlob)))
		{
			result.Log = "Could not read " + sourcePath;
			return result;
		}

		DxcBuffer sourceBuffer = {};
		sourceBuffer.Ptr = sourceBlob->GetBufferPointer();
		sourceBuffer.Size = sourceBlob->GetBufferSize();
		sourceBuffer.Encoding = DXC_CP_UTF8;

		// The source path goes first so diagnostics name the file and relative includes resolve from it
		std::vector<std::wstring> args;
		args.push_back(wideSourcePath);
		args.push_back(L"-E");
		args.push_back(ToWide(annotation.EntryPoint));
		args.push_back(L"-T");
		args.push_back(ToWide(GetProfile(annotation.Stage, settings)));
		for (const std::string& define : annotation.Defines)
		{
			args.push_back(L"-D");
			args.push_back(ToWide(define));
		}
		for (const std::wstring& root : m_IncludeRoots)
		{
			args.push_back(L"-I");
			args.push_back(root);
		}
		BuildSettingsArgs(settings, args);
		args.push_back(L"-Fd");
		args.push_back(ToWide(blobName + ".pdb"));

		std::vector<LPCWSTR> argPtrs;
		for (const std::wstring& arg : args)
		{
			argPtrs.push_back(arg.c_str());
		}

		ComPtr<IDxcResult> compileResult;
		HRESULT hr = m_Compiler->Compile(&sourceBuffer, argPtrs.data(), (UINT32)argPtrs.size(), m_IncludeHandler, IID_PPV_ARGS(&compileResult));

		HRESULT status = hr;
		if (SUCCEEDED(hr))
		{
			compileResult->GetStatus(&status);

			ComPtr<IDxcBlobUtf8> errors;
			compileResult->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&errors), nullptr);
			if (errors && errors->GetStringLength() > 0)
			{
				result.Log = errors->GetStringPointer();
			}
		}
		else
		{
			result.Log = "DXC Compile call failed";
		}

		if (SUCCEEDED(status))
		{
			ComPtr<IDxcBlob> object;
			compileResult->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&object), nullptr);
			if (object && object->GetBufferSize() > 0)
			{
				const uint8_t* data = (const uint8_t*)object->GetBufferPointer();
				result.Bytecode.assign(data, data + object->GetBufferSize());
				result.Success = true;
			}

			ComPtr<IDxcBlob> pdb;
			compileResult->GetOutput(DXC_OUT_PDB, IID_PPV_ARGS(&pdb), nullptr);
			if (pdb && pdb->GetBufferSize() > 0)
			{
				const uint8_t* data = (const uint8_t*)pdb->GetBufferPointer();
				result.Pdb.assign(data, data + pdb->GetBufferSize());
			}
		}

		auto endTime = std::chrono::high_resolution_clock::now();
		result.CompileTimeMs = std::chrono::duration<float, std::milli>(endTime - startTime).count();
		return result;
	}

	uint32_t ShaderCompiler::GetSettingsHash(const ShaderCompileSettings& settings) const
	{
		std::string hashed = k_HashSalt;
		hashed += " | " + m_Version;
		hashed += " | sm=" + std::to_string(settings.ShaderModelMajor) + "_" + std::to_string(settings.ShaderModelMinor);
		hashed += " |";

		std::vector<std::wstring> args;
		BuildSettingsArgs(settings, args);
		for (const std::wstring& arg : args)
		{
			hashed += " " + ToNarrow(arg);
		}

		uint64_t hash = Fnv1a64(hashed);
		return (uint32_t)(hash ^ (hash >> 32));
	}

	std::string ShaderCompiler::GetBlobName(const std::string& sourcePath, const std::string& entryPoint, const ShaderCompileSettings& settings) const
	{
		// ':' as well, so a file device path like "shadersrc:post/present.hlsl" gives "present"
		size_t slash = sourcePath.find_last_of("/\\:");
		std::string fileName = (slash == std::string::npos) ? sourcePath : sourcePath.substr(slash + 1);
		size_t dot = fileName.find_last_of('.');
		if (dot != std::string::npos)
		{
			fileName = fileName.substr(0, dot);
		}

		char hashText[9];
		snprintf(hashText, sizeof(hashText), "%08x", GetSettingsHash(settings));
		return fileName + "_" + entryPoint + "_" + hashText;
	}

	const std::string& ShaderCompiler::GetVersion() const
	{
		return m_Version;
	}

	bool ShaderCompiler::WriteBlob(const std::string& outputDir, const std::string& blobName, const ShaderCompileResult& result)
	{
		if (!result.Success || !CreateDirectories(outputDir))
		{
			return false;
		}

		std::string basePath = outputDir;
		if (!basePath.empty() && basePath.back() != '/' && basePath.back() != '\\')
		{
			basePath += "/";
		}
		basePath += blobName;

		// PDB first, so a .dxil on disk always has its PDB next to it
		if (!result.Pdb.empty() && !WriteFileAtomic(basePath + ".pdb", result.Pdb))
		{
			return false;
		}
		return WriteFileAtomic(basePath + ".dxil", result.Bytecode);
	}

	bool ShaderCompiler::ReadBlob(const std::string& path, std::vector<uint8_t>& outBytecode)
	{
		std::ifstream file(path, std::ios::binary | std::ios::ate);
		if (!file.is_open())
		{
			return false;
		}
		std::streamsize size = file.tellg();
		if (size <= 0)
		{
			return false;
		}
		outBytecode.resize((size_t)size);
		file.seekg(0, std::ios::beg);
		return (bool)file.read((char*)outBytecode.data(), size);
	}

	void ShaderCompiler::BuildSettingsArgs(const ShaderCompileSettings& settings, std::vector<std::wstring>& outArgs)
	{
		outArgs.push_back(ToWide(std::string("-") + ToString(settings.OptLevel)));
		outArgs.push_back(L"-Zi");
		outArgs.push_back(L"-Qstrip_debug");
		outArgs.push_back(L"-WX");
	}

	std::string ShaderCompiler::GetProfile(ShaderType stage, const ShaderCompileSettings& settings)
	{
		std::string prefix;
		switch (stage)
		{
			case ShaderType::Vertex: prefix = "vs"; break;
			case ShaderType::Pixel: prefix = "ps"; break;
			case ShaderType::Compute: prefix = "cs"; break;
			default: return "";
		}
		return prefix + "_" + std::to_string(settings.ShaderModelMajor) + "_" + std::to_string(settings.ShaderModelMinor);
	}
}
