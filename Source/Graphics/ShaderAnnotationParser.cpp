#include "Graphics/ShaderAnnotationParser.h"

#include <fstream>
#include <sstream>

namespace Graphics
{
	static void AppendError(std::string& outErrors, const std::string& path, uint32_t line, const std::string& message)
	{
		outErrors += path + "(" + std::to_string(line) + "): error: " + message + "\n";
	}

	static ShaderType StageFromTag(const std::string& tag)
	{
		if (tag == "@vs")
		{
			return ShaderType::Vertex;
		}
		if (tag == "@ps")
		{
			return ShaderType::Pixel;
		}
		if (tag == "@cs")
		{
			return ShaderType::Compute;
		}
		return ShaderType::Invalid;
	}

	bool ShaderAnnotationParser::ParseFile(const std::string& path, std::vector<ShaderAnnotation>& outAnnotations, std::string& outErrors)
	{
		outAnnotations.clear();

		std::ifstream file(path);
		if (!file.is_open())
		{
			AppendError(outErrors, path, 0, "could not open file");
			return false;
		}

		bool success = true;
		std::string lineText;
		uint32_t lineNumber = 0;
		while (std::getline(file, lineText))
		{
			++lineNumber;

			// Only lines that are a "//" comment followed by a tag count
			size_t start = lineText.find_first_not_of(" \t");
			if (start == std::string::npos || lineText.compare(start, 2, "//") != 0)
			{
				continue;
			}

			std::istringstream tokens(lineText.substr(start + 2));
			std::string tag;
			tokens >> tag;
			ShaderType stage = StageFromTag(tag);
			if (stage == ShaderType::Invalid)
			{
				continue;
			}

			ShaderAnnotation annotation;
			annotation.Stage = stage;
			annotation.Line = lineNumber;
			if (!(tokens >> annotation.EntryPoint))
			{
				AppendError(outErrors, path, lineNumber, tag + " is missing an entry point");
				success = false;
				continue;
			}

			std::string define;
			while (tokens >> define)
			{
				annotation.Defines.push_back(define);
			}

			const ShaderAnnotation* existing = Find(outAnnotations, annotation.EntryPoint);
			if (existing)
			{
				AppendError(outErrors, path, lineNumber, "entry point '" + annotation.EntryPoint + "' already declared on line " + std::to_string(existing->Line));
				success = false;
				continue;
			}

			outAnnotations.push_back(annotation);
		}

		return success;
	}

	const ShaderAnnotation* ShaderAnnotationParser::Find(const std::vector<ShaderAnnotation>& annotations, const std::string& entryPoint)
	{
		for (const ShaderAnnotation& annotation : annotations)
		{
			if (annotation.EntryPoint == entryPoint)
			{
				return &annotation;
			}
		}
		return nullptr;
	}
}
