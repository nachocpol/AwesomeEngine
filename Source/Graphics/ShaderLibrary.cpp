#include "Graphics/ShaderLibrary.h"

#include "Core/FileSystem.h"
#include "Core/Logging.h"

#include <chrono>
#include <cstring>

namespace Graphics
{
	const char* ToString(ShaderStalePolicy policy)
	{
		switch (policy)
		{
			case ShaderStalePolicy::None: return "None";
			case ShaderStalePolicy::Warn: return "Warn";
			case ShaderStalePolicy::Recompile: return "Recompile";
		}
		return "Unknown";
	}

	bool FromString(const char* str, ShaderStalePolicy& outPolicy)
	{
		const ShaderStalePolicy policies[] = { ShaderStalePolicy::None, ShaderStalePolicy::Warn, ShaderStalePolicy::Recompile };
		for (ShaderStalePolicy policy : policies)
		{
			if (str && _stricmp(str, ToString(policy)) == 0)
			{
				outPolicy = policy;
				return true;
			}
		}
		return false;
	}

	const char* ToString(ShaderOrigin origin)
	{
		return origin == ShaderOrigin::Blob ? "Blob" : "Compiled";
	}

	const char* ToString(ShaderStatus status)
	{
		switch (status)
		{
			case ShaderStatus::Ok: return "Ok";
			case ShaderStatus::Stale: return "Stale";
			case ShaderStatus::Warnings: return "Warnings";
			case ShaderStatus::Error: return "Error";
		}
		return "Unknown";
	}

	ShaderLibrary::ShaderLibrary()
		: m_Scanner(std::vector<std::string>())
		, m_Initialized(false)
	{
	}

	bool ShaderLibrary::Initialize(const ShaderLibrarySettings& settings)
	{
		m_Settings = settings;

		m_OutputDir = settings.OutputDir;
		if (!Core::FileSystem::GetInstance()->FixupPath(m_OutputDir, false))
		{
			ERR("Shader output folder '%s' does not resolve to a path", settings.OutputDir.c_str());
			return false;
		}

		// Every shadersrc root is an include root, same as shaderc's --root
		m_IncludeRoots.clear();
		Core::FileSystem::GetInstance()->GetPathsForIdentifier("shadersrc", m_IncludeRoots);
		m_Scanner = ShaderDependencyScanner(m_IncludeRoots);

		// The compiler is always needed: its version is part of every blob name
		if (!m_Compiler.Initialize(m_IncludeRoots))
		{
			ERR("Could not create the DXC shader compiler");
			return false;
		}

		INFO("Shader library: DXC %s, %s, stale policy %s, blobs in '%s'", m_Compiler.GetVersion().c_str(), ToString(settings.Compile.OptLevel), ToString(settings.StalePolicy), m_OutputDir.c_str());
		m_Initialized = true;
		return true;
	}

	bool ShaderLibrary::IsInitialized() const
	{
		return m_Initialized;
	}

	const ShaderEntry* ShaderLibrary::GetOrLoad(const ShaderDescription& desc)
	{
		int existing = FindEntry(desc);
		if (existing >= 0)
		{
			return &m_Entries[existing];
		}
		if (!m_Initialized)
		{
			ERR("Shader library used before InitializeShaderLibrary: %s %s", desc.ShaderPath.c_str(), desc.ShaderEntryPoint.c_str());
			return nullptr;
		}

		auto startTime = std::chrono::high_resolution_clock::now();

		m_Entries.push_back(ShaderEntry());
		ShaderEntry& entry = m_Entries.back();
		entry.Desc = desc;
		entry.Settings = m_Settings.Compile;
		entry.BlobName = m_Compiler.GetBlobName(desc.ShaderPath, desc.ShaderEntryPoint, entry.Settings);

		// The source is optional when its blob exists, but if it is there its annotation must be valid
		entry.SourcePath = desc.ShaderPath;
		if (!Core::FileSystem::GetInstance()->FixupPath(entry.SourcePath))
		{
			entry.SourcePath.clear();
		}
		bool hasSource = !entry.SourcePath.empty();
		bool annotationValid = hasSource && ResolveAnnotation(entry);

		std::string blobPath = GetBlobPath(entry);
		bool hasBlob = Core::FileSystem::GetInstance()->FileExists(blobPath);

		if (hasSource && !annotationValid)
		{
			// Nothing to load, ResolveAnnotation already filled the log
		}
		else if (!hasBlob)
		{
			if (!hasSource)
			{
				entry.Status = ShaderStatus::Error;
				entry.Log = "Neither the blob '" + blobPath + "' nor the source '" + desc.ShaderPath + "' exist";
			}
			else
			{
				CompileAndWrite(entry);
			}
		}
		else if (hasSource && m_Settings.StalePolicy != ShaderStalePolicy::None && m_Scanner.IsBlobStale(entry.SourcePath, blobPath))
		{
			if (m_Settings.StalePolicy == ShaderStalePolicy::Warn)
			{
				LoadBlob(entry);
				if (entry.Status != ShaderStatus::Error)
				{
					entry.Status = ShaderStatus::Stale;
					WARN("Shader blob %s is older than its source", entry.BlobName.c_str());
				}
			}
			else
			{
				WARN("Shader blob %s is older than its source, recompiling", entry.BlobName.c_str());
				if (!CompileAndWrite(entry))
				{
					// Keep the app running on the old blob, the entry stays marked as an error
					std::string compileLog = entry.Log;
					LoadBlob(entry);
					entry.Status = ShaderStatus::Error;
					entry.Log = compileLog + "\nUsing the stale blob instead.";
				}
			}
		}
		else
		{
			LoadBlob(entry);
		}

		auto endTime = std::chrono::high_resolution_clock::now();
		entry.LoadTimeMs = std::chrono::duration<float, std::milli>(endTime - startTime).count();

		if (entry.Status == ShaderStatus::Error)
		{
			ERR("Shader %s (%s) failed to load:\n%s", desc.ShaderEntryPoint.c_str(), desc.ShaderPath.c_str(), entry.Log.c_str());
		}
		return &entry;
	}

	bool ShaderLibrary::Reload(size_t index)
	{
		if (index >= m_Entries.size())
		{
			return false;
		}

		ShaderEntry& entry = m_Entries[index];
		auto startTime = std::chrono::high_resolution_clock::now();

		// Includes may have changed since the last scan
		m_Scanner = ShaderDependencyScanner(m_IncludeRoots);

		entry.SourcePath = entry.Desc.ShaderPath;
		bool success = false;
		if (!Core::FileSystem::GetInstance()->FixupPath(entry.SourcePath))
		{
			entry.SourcePath.clear();
			entry.Status = ShaderStatus::Error;
			entry.Log = "Source '" + entry.Desc.ShaderPath + "' not found";
		}
		else if (ResolveAnnotation(entry))
		{
			success = CompileAndWrite(entry);
		}

		auto endTime = std::chrono::high_resolution_clock::now();
		entry.LoadTimeMs = std::chrono::duration<float, std::milli>(endTime - startTime).count();

		if (success)
		{
			INFO("Reloaded shader %s", entry.BlobName.c_str());
		}
		else
		{
			ERR("Shader %s (%s) failed to reload:\n%s", entry.Desc.ShaderEntryPoint.c_str(), entry.Desc.ShaderPath.c_str(), entry.Log.c_str());
		}
		return success;
	}

	int ShaderLibrary::FindEntry(const ShaderDescription& desc) const
	{
		for (size_t i = 0; i < m_Entries.size(); ++i)
		{
			const ShaderDescription& cur = m_Entries[i].Desc;
			// The type is part of the key, so asking for an entry point with the wrong stage gets its own (error) entry
			if (cur.ShaderPath == desc.ShaderPath && cur.ShaderEntryPoint == desc.ShaderEntryPoint && cur.Type == desc.Type)
			{
				return (int)i;
			}
		}
		return -1;
	}

	const std::deque<ShaderEntry>& ShaderLibrary::GetEntries() const
	{
		return m_Entries;
	}

	bool ShaderLibrary::ResolveAnnotation(ShaderEntry& entry)
	{
		std::vector<ShaderAnnotation> annotations;
		std::string errors;
		bool parsed = ShaderAnnotationParser::ParseFile(entry.SourcePath, annotations, errors);

		const ShaderAnnotation* annotation = ShaderAnnotationParser::Find(annotations, entry.Desc.ShaderEntryPoint);
		if (!annotation)
		{
			entry.Status = ShaderStatus::Error;
			entry.Log = errors + entry.SourcePath + ": error: no annotation for entry point '" + entry.Desc.ShaderEntryPoint + "' (add // @vs, @ps or @cs " + entry.Desc.ShaderEntryPoint + ")";
			return false;
		}
		if (annotation->Stage != entry.Desc.Type)
		{
			entry.Status = ShaderStatus::Error;
			entry.Log = entry.SourcePath + "(" + std::to_string(annotation->Line) + "): error: '" + entry.Desc.ShaderEntryPoint + "' is annotated with a different stage than the pipeline uses it for";
			return false;
		}

		// Errors on other lines of the file don't stop this entry point from being used
		if (!parsed)
		{
			WARN("%s", errors.c_str());
		}
		entry.Annotation = *annotation;
		return true;
	}

	bool ShaderLibrary::LoadBlob(ShaderEntry& entry)
	{
		std::string blobPath = GetBlobPath(entry);
		std::vector<uint8_t> bytecode;
		if (!ShaderCompiler::ReadBlob(blobPath, bytecode))
		{
			entry.Status = ShaderStatus::Error;
			entry.Log = "Could not read '" + blobPath + "'";
			return false;
		}

		entry.Bytecode.swap(bytecode);
		entry.Origin = ShaderOrigin::Blob;
		entry.Status = ShaderStatus::Ok;
		entry.Log.clear();
		return true;
	}

	bool ShaderLibrary::CompileAndWrite(ShaderEntry& entry)
	{
		// The settings may have been changed for this entry, so the name may have too
		entry.BlobName = m_Compiler.GetBlobName(entry.Desc.ShaderPath, entry.Desc.ShaderEntryPoint, entry.Settings);

		ShaderCompileResult result = m_Compiler.Compile(entry.SourcePath, entry.Annotation, entry.Settings, entry.BlobName);
		entry.Log = result.Log;
		if (!result.Success)
		{
			entry.Status = ShaderStatus::Error;
			return false;
		}

		// A failed write only costs a compile next run, the bytecode is still usable
		if (!ShaderCompiler::WriteBlob(m_OutputDir, entry.BlobName, result))
		{
			WARN("Could not write shader blob %s to '%s'", entry.BlobName.c_str(), m_OutputDir.c_str());
		}

		entry.Bytecode.swap(result.Bytecode);
		entry.Origin = ShaderOrigin::Compiled;
		entry.Status = entry.Log.empty() ? ShaderStatus::Ok : ShaderStatus::Warnings;
		return true;
	}

	std::string ShaderLibrary::GetBlobPath(const ShaderEntry& entry) const
	{
		std::string path = m_OutputDir;
		if (!path.empty() && path.back() != '/' && path.back() != '\\')
		{
			path += "/";
		}
		return path + entry.BlobName + ".dxil";
	}
}
