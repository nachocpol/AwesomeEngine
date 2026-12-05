#include "Shaderc.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <regex>
#include <set>

namespace fs = std::filesystem;

static void PrintUsage()
{
	printf("usage: shaderc --root <dir>... --out <dir> [--opt Od|O0|O1|O2|O3] [--debug] [--force] [--clean] [--verbose]\n");
	printf("  --root     folder searched (recursively) for annotated .hlsl files, also an include root. Repeatable.\n");
	printf("  --out      folder the .dxil and .pdb blobs are written to\n");
	printf("  --opt      optimisation level, O3 by default\n");
	printf("  --debug    same as --opt Od\n");
	printf("  --force    rebuild every shader\n");
	printf("  --clean    also remove blobs built with other settings\n");
	printf("  --verbose  print shaders that are up to date\n");
}

static std::string ToLower(std::string str)
{
	std::transform(str.begin(), str.end(), str.begin(), [](unsigned char c) { return (char)tolower(c); });
	return str;
}

// DXC prints "file:line:col: error: ..."; Visual Studio wants "file(line,col): error: ..." to make it clickable
static std::string ToMsvcDiagnostics(const std::string& log)
{
	static const std::regex s_Location(R"(^(.+?):(\d+):(\d+): (error|warning|note))", std::regex::multiline);
	return std::regex_replace(log, s_Location, "$1($2,$3): $4");
}

bool Shaderc::ParseCommandLine(int argc, char** argv)
{
	for (int i = 1; i < argc; ++i)
	{
		std::string arg = argv[i];
		bool hasValue = (i + 1 < argc);
		if (arg == "--root" && hasValue)
		{
			m_Roots.push_back(argv[++i]);
		}
		else if (arg == "--out" && hasValue)
		{
			m_OutputDir = argv[++i];
		}
		else if (arg == "--opt" && hasValue)
		{
			if (!Graphics::FromString(argv[++i], m_Settings.OptLevel))
			{
				fprintf(stderr, "shaderc: error: unknown opt level '%s'\n", argv[i]);
				PrintUsage();
				return false;
			}
		}
		else if (arg == "--debug")
		{
			m_Settings.OptLevel = Graphics::ShaderOptLevel::Od;
		}
		else if (arg == "--force")
		{
			m_Force = true;
		}
		else if (arg == "--clean")
		{
			m_Clean = true;
		}
		else if (arg == "--verbose")
		{
			m_Verbose = true;
		}
		else
		{
			fprintf(stderr, "shaderc: error: unknown or incomplete argument '%s'\n", arg.c_str());
			PrintUsage();
			return false;
		}
	}

	if (m_Roots.empty() || m_OutputDir.empty())
	{
		fprintf(stderr, "shaderc: error: --root and --out are required\n");
		PrintUsage();
		return false;
	}

	for (std::string& root : m_Roots)
	{
		std::error_code error;
		if (!fs::is_directory(root, error))
		{
			fprintf(stderr, "shaderc: error: root '%s' is not a folder\n", root.c_str());
			return false;
		}
		// Absolute paths make the diagnostics clickable from any working directory
		root = fs::absolute(root).lexically_normal().string();
	}
	return true;
}

int Shaderc::Run()
{
	if (!m_Compiler.Initialize(m_Roots))
	{
		fprintf(stderr, "shaderc: error: could not create the DXC compiler\n");
		return 1;
	}

	printf("shaderc: DXC %s, %s, out %s\n", m_Compiler.GetVersion().c_str(), Graphics::ToString(m_Settings.OptLevel), m_OutputDir.c_str());

	bool gathered = GatherJobs();

	// Clashing names would overwrite each other's blobs, so nothing is built
	if (!ValidateNames())
	{
		m_Compiler.Release();
		return 1;
	}

	// Orphans are only removed when every file parsed, otherwise the list of entry points is incomplete
	if (gathered)
	{
		RemoveOrphans();
	}
	bool built = Build();

	m_Compiler.Release();
	return (gathered && built) ? 0 : 1;
}

bool Shaderc::GatherJobs()
{
	bool success = true;
	for (const std::string& root : m_Roots)
	{
		std::vector<fs::path> files;
		for (const fs::directory_entry& entry : fs::recursive_directory_iterator(root))
		{
			if (entry.is_regular_file() && ToLower(entry.path().extension().string()) == ".hlsl")
			{
				files.push_back(entry.path());
			}
		}
		// Directory order isn't guaranteed, sorting keeps the output stable between runs
		std::sort(files.begin(), files.end());

		for (const fs::path& file : files)
		{
			std::string sourcePath = file.lexically_normal().string();
			std::vector<Graphics::ShaderAnnotation> annotations;
			std::string errors;
			if (!Graphics::ShaderAnnotationParser::ParseFile(sourcePath, annotations, errors))
			{
				fprintf(stderr, "%s", errors.c_str());
				success = false;
			}

			// Files without annotations are include-only
			for (const Graphics::ShaderAnnotation& annotation : annotations)
			{
				ShaderJob job;
				job.SourcePath = sourcePath;
				job.Annotation = annotation;
				job.BlobName = m_Compiler.GetBlobName(sourcePath, annotation.EntryPoint, m_Settings);
				m_Jobs.push_back(job);
			}
		}
	}
	return success;
}

bool Shaderc::ValidateNames()
{
	// Blob names drop the folder, so <file>_<entry> must be unique across every root. Case is ignored for Windows.
	bool success = true;
	std::map<std::string, const ShaderJob*> seen;
	for (const ShaderJob& job : m_Jobs)
	{
		std::string key = ToLower(fs::path(job.SourcePath).stem().string() + "_" + job.Annotation.EntryPoint);
		auto existing = seen.find(key);
		if (existing != seen.end())
		{
			fprintf(stderr, "%s(%u): error: '%s' clashes with %s(%u), <file>_<entry> must be unique\n",
				job.SourcePath.c_str(), job.Annotation.Line, job.Annotation.EntryPoint.c_str(),
				existing->second->SourcePath.c_str(), existing->second->Annotation.Line);
			success = false;
			continue;
		}
		seen[key] = &job;
	}
	return success;
}

bool Shaderc::Build()
{
	Graphics::ShaderDependencyScanner scanner(m_Roots);
	uint32_t compiled = 0;
	uint32_t upToDate = 0;
	uint32_t failed = 0;

	for (const ShaderJob& job : m_Jobs)
	{
		std::string blobPath = (fs::path(m_OutputDir) / (job.BlobName + ".dxil")).string();
		if (!m_Force && !scanner.IsBlobStale(job.SourcePath, blobPath))
		{
			if (m_Verbose)
			{
				printf("  up to date  %s\n", job.BlobName.c_str());
			}
			++upToDate;
			continue;
		}

		Graphics::ShaderCompileResult result = m_Compiler.Compile(job.SourcePath, job.Annotation, m_Settings, job.BlobName);
		if (!result.Log.empty())
		{
			fprintf(result.Success ? stdout : stderr, "%s", ToMsvcDiagnostics(result.Log).c_str());
		}

		if (!result.Success)
		{
			fprintf(stderr, "%s(%u): error: %s failed to compile\n", job.SourcePath.c_str(), job.Annotation.Line, job.Annotation.EntryPoint.c_str());
			++failed;
			continue;
		}

		if (!Graphics::ShaderCompiler::WriteBlob(m_OutputDir, job.BlobName, result))
		{
			fprintf(stderr, "%s(%u): error: could not write %s\n", job.SourcePath.c_str(), job.Annotation.Line, blobPath.c_str());
			++failed;
			continue;
		}

		printf("  compiled    %s (%.1f ms)\n", job.BlobName.c_str(), result.CompileTimeMs);
		++compiled;
	}

	printf("shaderc: %u compiled, %u up to date, %u failed\n", compiled, upToDate, failed);
	return failed == 0;
}

void Shaderc::RemoveOrphans()
{
	std::error_code error;
	if (!fs::is_directory(m_OutputDir, error))
	{
		return;
	}

	std::set<std::string> knownNames;
	std::set<std::string> currentBlobs;
	for (const ShaderJob& job : m_Jobs)
	{
		knownNames.insert(ToLower(fs::path(job.SourcePath).stem().string() + "_" + job.Annotation.EntryPoint));
		currentBlobs.insert(ToLower(job.BlobName));
	}

	static const std::regex s_BlobName(R"(^(.+)_[0-9a-f]{8}$)");
	for (const fs::directory_entry& entry : fs::directory_iterator(m_OutputDir))
	{
		if (!entry.is_regular_file())
		{
			continue;
		}

		// Leftover .tmp files come from interrupted writes
		std::string fileName = ToLower(entry.path().filename().string());
		bool remove = false;
		if (fileName.size() > 4 && fileName.compare(fileName.size() - 4, 4, ".tmp") == 0)
		{
			remove = true;
		}
		else
		{
			std::string extension = ToLower(entry.path().extension().string());
			if (extension != ".dxil" && extension != ".pdb")
			{
				continue;
			}

			std::string stem = ToLower(entry.path().stem().string());
			std::smatch match;
			if (!std::regex_match(stem, match, s_BlobName))
			{
				continue;
			}
			bool orphan = (knownNames.count(match[1].str()) == 0);
			bool otherSettings = (currentBlobs.count(stem) == 0);
			remove = orphan || (m_Clean && otherSettings);
		}

		if (remove)
		{
			if (m_Verbose)
			{
				printf("  removed     %s\n", entry.path().filename().string().c_str());
			}
			fs::remove(entry.path(), error);
		}
	}
}
