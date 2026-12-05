#pragma once

#include "Graphics/ShaderCompiler.h"
#include "Graphics/ShaderDependencyScanner.h"

#include <string>
#include <vector>

// Offline shader compiler: finds every annotated entry point under the roots and writes blobs to the output folder.
class Shaderc
{
public:
	// Prints usage and returns false on bad arguments.
	bool ParseCommandLine(int argc, char** argv);
	// Returns the process exit code: 0 if every shader is up to date or compiled.
	int Run();

private:
	struct ShaderJob
	{
		std::string SourcePath;
		Graphics::ShaderAnnotation Annotation;
		std::string BlobName;
	};

	bool GatherJobs();
	bool ValidateNames();
	bool Build();
	void RemoveOrphans();

	std::vector<std::string> m_Roots;
	std::string m_OutputDir;
	Graphics::ShaderCompileSettings m_Settings;
	bool m_Force = false;
	bool m_Clean = false;
	bool m_Verbose = false;

	Graphics::ShaderCompiler m_Compiler;
	std::vector<ShaderJob> m_Jobs;
};
