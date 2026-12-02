#include "Graphics/ShaderCompiler.h"
#include "Graphics/GraphicsInterface.h"
#include "Core/FileSystem.h"

#include <Windows.h>
#include <wrl/client.h>
#include "dxcapi.h"

#include <atomic>
#include <chrono>
#include <mutex>

#pragma comment(lib, "ole32")

using Microsoft::WRL::ComPtr;

namespace Graphics
{
	struct DxcThreadContext
	{
		ComPtr<IDxcCompiler3> Compiler;
		ComPtr<IDxcUtils> Utils;
		ComPtr<IDxcIncludeHandler> DefaultIncludeHandler;
		bool Valid = false;
	};

	static thread_local DxcThreadContext s_ThreadContext;
	static std::atomic<uint8_t> s_DefaultOptLevel((uint8_t)0xFF);
	static std::once_flag s_VersionOnce;
	static std::string s_CompilerVersion;

	static DxcThreadContext& GetThreadContext()
	{
		DxcThreadContext& ctx = s_ThreadContext;
		if (!ctx.Valid)
		{
			DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&ctx.Compiler));
			DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(&ctx.Utils));
			if (ctx.Utils)
			{
				ctx.Utils->CreateDefaultIncludeHandler(&ctx.DefaultIncludeHandler);
			}
			ctx.Valid = ctx.Compiler && ctx.Utils && ctx.DefaultIncludeHandler;
		}
		return ctx;
	}

	static std::wstring ToWide(const std::string& str)
	{
		if (str.empty())
		{
			return std::wstring();
		}
		int len = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.size(), nullptr, 0);
		std::wstring res(len, L'\0');
		MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.size(), &res[0], len);
		return res;
	}

	static std::string ToNarrow(const wchar_t* str)
	{
		if (!str || !str[0])
		{
			return std::string();
		}
		int len = WideCharToMultiByte(CP_UTF8, 0, str, -1, nullptr, 0, nullptr, nullptr);
		std::string res(len, '\0');
		WideCharToMultiByte(CP_UTF8, 0, str, -1, &res[0], len, nullptr, nullptr);
		res.resize(len - 1);
		return res;
	}

	static std::wstring GetFullPath(const wchar_t* path)
	{
		DWORD len = GetFullPathNameW(path, 0, nullptr, nullptr);
		if (len == 0)
		{
			return path;
		}
		std::wstring res(len, L'\0');
		len = GetFullPathNameW(path, len, &res[0], nullptr);
		res.resize(len);
		return res;
	}

	static void HashBytes(uint64_t& hash, const void* data, size_t size)
	{
		const uint8_t* bytes = (const uint8_t*)data;
		for (size_t i = 0; i < size; ++i)
		{
			hash ^= bytes[i];
			hash *= 1099511628211ull;
		}
	}

	static void HashString(uint64_t& hash, const std::string& str)
	{
		HashBytes(hash, str.c_str(), str.size() + 1);
	}

	static void HashString(uint64_t& hash, const std::wstring& str)
	{
		HashBytes(hash, str.c_str(), (str.size() + 1) * sizeof(wchar_t));
	}

	static std::string HashToString(uint64_t hash)
	{
		char buf[17];
		snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)hash);
		return buf;
	}

	// Wraps the default handler and records every file it opens.
	class RecordingIncludeHandler : public IDxcIncludeHandler
	{
	public:
		RecordingIncludeHandler(IDxcIncludeHandler* inner, std::vector<std::string>& outDeps) :
			m_Inner(inner),
			m_Deps(outDeps)
		{
		}

		HRESULT STDMETHODCALLTYPE LoadSource(LPCWSTR fileName, IDxcBlob** includeSource) override
		{
			HRESULT hr = m_Inner->LoadSource(fileName, includeSource);
			if (SUCCEEDED(hr) && includeSource && *includeSource)
			{
				std::string dep = ToNarrow(GetFullPath(fileName).c_str());
				bool found = false;
				for (const std::string& cur : m_Deps)
				{
					if (_stricmp(cur.c_str(), dep.c_str()) == 0)
					{
						found = true;
						break;
					}
				}
				if (!found)
				{
					m_Deps.push_back(dep);
				}
			}
			return hr;
		}

		HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override
		{
			if (!object)
			{
				return E_POINTER;
			}
			if (riid == __uuidof(IDxcIncludeHandler) || riid == __uuidof(IUnknown))
			{
				*object = static_cast<IDxcIncludeHandler*>(this);
				AddRef();
				return S_OK;
			}
			*object = nullptr;
			return E_NOINTERFACE;
		}

		// Lives on the stack for the duration of a compile.
		ULONG STDMETHODCALLTYPE AddRef() override { return ++m_RefCount; }
		ULONG STDMETHODCALLTYPE Release() override { return --m_RefCount; }

	private:
		IDxcIncludeHandler* m_Inner;
		std::vector<std::string>& m_Deps;
		ULONG m_RefCount = 1;
	};

	static const wchar_t* GetOptArg(ShaderOptLevel level)
	{
		switch (level)
		{
		case ShaderOptLevel::Debug:	return DXC_ARG_SKIP_OPTIMIZATIONS;
		case ShaderOptLevel::O0:	return DXC_ARG_OPTIMIZATION_LEVEL0;
		case ShaderOptLevel::O1:	return DXC_ARG_OPTIMIZATION_LEVEL1;
		case ShaderOptLevel::O2:	return DXC_ARG_OPTIMIZATION_LEVEL2;
		case ShaderOptLevel::Optimized:
		default:					return DXC_ARG_OPTIMIZATION_LEVEL3;
		}
	}

	// Arguments that affect the output. Paths (source, includes, pdb name) are excluded.
	static void BuildHashedArgs(const ShaderKey& key, std::vector<std::wstring>& args)
	{
		args.push_back(L"-E");
		args.push_back(ToWide(key.EntryPoint));
		args.push_back(L"-T");
		args.push_back(ToWide(key.Profile));
		for (const std::string& define : key.Defines)
		{
			args.push_back(L"-D");
			args.push_back(ToWide(define));
		}
		args.push_back(DXC_ARG_WARNINGS_ARE_ERRORS);
		args.push_back(GetOptArg(key.OptLevel));
		args.push_back(DXC_ARG_DEBUG);
		args.push_back(L"-Qstrip_debug");
	}

	static uint64_t HashKey(const ShaderKey& key, const std::vector<std::wstring>& hashedArgs)
	{
		uint64_t hash = 14695981039346656037ull;
		HashString(hash, std::string("fireline-shader-v1"));
		HashString(hash, ShaderCompiler::GetCompilerVersion());
		HashString(hash, key.VirtualPath);
		for (const std::wstring& arg : hashedArgs)
		{
			HashString(hash, arg);
		}
		return hash;
	}

	const char* ToString(ShaderOptLevel level)
	{
		switch (level)
		{
		case ShaderOptLevel::Optimized:	return "Optimized";
		case ShaderOptLevel::Debug:		return "Debug";
		case ShaderOptLevel::O0:		return "O0";
		case ShaderOptLevel::O1:		return "O1";
		case ShaderOptLevel::O2:		return "O2";
		default:						return "Unknown";
		}
	}

	bool ShaderKey::operator==(const ShaderKey& other) const
	{
		return VirtualPath == other.VirtualPath &&
			EntryPoint == other.EntryPoint &&
			Stage == other.Stage &&
			Profile == other.Profile &&
			Defines == other.Defines &&
			OptLevel == other.OptLevel;
	}

	ShaderOptLevel ShaderCompiler::GetDefaultOptLevel()
	{
		uint8_t level = s_DefaultOptLevel.load();
		if (level == 0xFF)
		{
			const wchar_t* cmdLine = GetCommandLineW();
			bool debug = cmdLine && wcsstr(cmdLine, L"-shader-debug") != nullptr;
			level = (uint8_t)(debug ? ShaderOptLevel::Debug : ShaderOptLevel::Optimized);
			uint8_t expected = 0xFF;
			s_DefaultOptLevel.compare_exchange_strong(expected, level);
			level = s_DefaultOptLevel.load();
		}
		return (ShaderOptLevel)level;
	}

	void ShaderCompiler::SetDefaultOptLevel(ShaderOptLevel level)
	{
		s_DefaultOptLevel.store((uint8_t)level);
	}

	std::string ShaderCompiler::GetProfile(ShaderType stage)
	{
		const char* prefix = nullptr;
		switch (stage)
		{
		case ShaderType::Vertex:	prefix = "vs"; break;
		case ShaderType::Pixel:		prefix = "ps"; break;
		case ShaderType::Compute:	prefix = "cs"; break;
		default:					return std::string();
		}
		char buf[16];
		snprintf(buf, sizeof(buf), "%s_%u_%u", prefix, k_ShaderModelMajor, k_ShaderModelMinor);
		return buf;
	}

	ShaderKey ShaderCompiler::MakeKey(const ShaderDescription& desc)
	{
		return MakeKey(desc, GetDefaultOptLevel());
	}

	ShaderKey ShaderCompiler::MakeKey(const ShaderDescription& desc, ShaderOptLevel optLevel)
	{
		ShaderKey key;
		key.VirtualPath = desc.ShaderPath;
		key.EntryPoint = desc.ShaderEntryPoint;
		key.Stage = desc.Type;
		key.Profile = GetProfile(desc.Type);
		key.Defines = desc.Defines;
		key.OptLevel = optLevel;
		return key;
	}

	const std::string& ShaderCompiler::GetCompilerVersion()
	{
		std::call_once(s_VersionOnce, []()
		{
			s_CompilerVersion = "unknown";
			DxcThreadContext& ctx = GetThreadContext();
			if (!ctx.Valid)
			{
				return;
			}
			ComPtr<IDxcVersionInfo> versionInfo;
			if (FAILED(ctx.Compiler.As(&versionInfo)))
			{
				return;
			}
			UINT32 major = 0;
			UINT32 minor = 0;
			versionInfo->GetVersion(&major, &minor);
			char buf[256];
			snprintf(buf, sizeof(buf), "%u.%u", major, minor);
			s_CompilerVersion = buf;

			ComPtr<IDxcVersionInfo2> versionInfo2;
			if (SUCCEEDED(ctx.Compiler.As(&versionInfo2)))
			{
				UINT32 commitCount = 0;
				char* commitHash = nullptr;
				if (SUCCEEDED(versionInfo2->GetCommitInfo(&commitCount, &commitHash)))
				{
					snprintf(buf, sizeof(buf), " (commit %u %s)", commitCount, commitHash ? commitHash : "");
					s_CompilerVersion += buf;
					CoTaskMemFree(commitHash);
				}
			}
		});
		return s_CompilerVersion;
	}

	uint64_t ShaderCompiler::ComputeHash(const ShaderKey& key)
	{
		std::vector<std::wstring> hashedArgs;
		BuildHashedArgs(key, hashedArgs);
		return HashKey(key, hashedArgs);
	}

	CompileResult ShaderCompiler::Compile(const ShaderKey& key)
	{
		std::chrono::high_resolution_clock::time_point start = std::chrono::high_resolution_clock::now();

		CompileResult result;
		DxcThreadContext& ctx = GetThreadContext();
		if (!ctx.Valid)
		{
			result.Log = "Failed to create the DXC compiler (is dxcompiler.dll next to the executable?)";
			return result;
		}

		if (key.Profile.empty())
		{
			result.Log = "Invalid shader stage for " + key.VirtualPath + ":" + key.EntryPoint;
			return result;
		}

		std::string resolvedPath = key.VirtualPath;
		if (!Core::FileSystem::GetInstance()->FixupPath(resolvedPath))
		{
			result.Log = "Could not resolve shader path: " + key.VirtualPath;
			return result;
		}
		std::wstring sourcePath = GetFullPath(ToWide(resolvedPath).c_str());
		result.Dependencies.push_back(ToNarrow(sourcePath.c_str()));

		ComPtr<IDxcBlobEncoding> sourceBlob;
		if (FAILED(ctx.Utils->LoadFile(sourcePath.c_str(), nullptr, &sourceBlob)) || !sourceBlob)
		{
			result.Log = "Could not read shader file: " + result.Dependencies[0];
			return result;
		}

		DxcBuffer sourceBuffer = {};
		sourceBuffer.Ptr = sourceBlob->GetBufferPointer();
		sourceBuffer.Size = sourceBlob->GetBufferSize();
		sourceBuffer.Encoding = DXC_CP_UTF8;

		std::vector<std::wstring> args;
		BuildHashedArgs(key, args);
		result.Hash = HashKey(key, args);
		result.PdbName = HashToString(result.Hash) + ".pdb";

		args.insert(args.begin(), sourcePath);
		args.push_back(L"-Fd");
		args.push_back(ToWide(result.PdbName));

		// Every shadersrc root is an include directory
		std::vector<std::string> roots;
		Core::FileSystem::GetInstance()->GetPathsForIdentifier("shadersrc", roots);
		for (const std::string& root : roots)
		{
			args.push_back(L"-I");
			args.push_back(ToWide(root));
		}

		std::vector<LPCWSTR> argPtrs;
		argPtrs.reserve(args.size());
		for (const std::wstring& arg : args)
		{
			argPtrs.push_back(arg.c_str());
		}

		RecordingIncludeHandler includeHandler(ctx.DefaultIncludeHandler.Get(), result.Dependencies);
		ComPtr<IDxcResult> compileResult;
		HRESULT hr = ctx.Compiler->Compile(&sourceBuffer, argPtrs.data(), (UINT32)argPtrs.size(), &includeHandler, IID_PPV_ARGS(&compileResult));
		if (FAILED(hr) || !compileResult)
		{
			result.Log = "DXC Compile call failed for " + key.VirtualPath + ":" + key.EntryPoint;
			return result;
		}

		ComPtr<IDxcBlobUtf8> errors;
		compileResult->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&errors), nullptr);
		if (errors && errors->GetStringLength() > 0)
		{
			result.Log.assign(errors->GetStringPointer(), errors->GetStringLength());
		}

		HRESULT status = E_FAIL;
		compileResult->GetStatus(&status);
		if (SUCCEEDED(status))
		{
			ComPtr<IDxcBlob> object;
			compileResult->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&object), nullptr);
			if (object && object->GetBufferSize() > 0)
			{
				const uint8_t* data = (const uint8_t*)object->GetBufferPointer();
				result.Dxil.assign(data, data + object->GetBufferSize());
				result.Success = true;
			}

			ComPtr<IDxcBlob> pdb;
			ComPtr<IDxcBlobUtf16> pdbName;
			compileResult->GetOutput(DXC_OUT_PDB, IID_PPV_ARGS(&pdb), &pdbName);
			if (pdb && pdb->GetBufferSize() > 0)
			{
				const uint8_t* data = (const uint8_t*)pdb->GetBufferPointer();
				result.Pdb.assign(data, data + pdb->GetBufferSize());
			}
			if (pdbName && pdbName->GetStringLength() > 0)
			{
				result.PdbName = ToNarrow(pdbName->GetStringPointer());
			}
		}

		std::chrono::duration<float, std::milli> elapsed = std::chrono::high_resolution_clock::now() - start;
		result.CompileTimeMs = elapsed.count();
		return result;
	}
}
