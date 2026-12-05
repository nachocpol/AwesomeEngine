#pragma once

#include "Graphics/GraphicsTypes.h"

#include <string>
#include <vector>

namespace Graphics
{
	// One "// @vs EntryPoint DEFINE DEFINE=VALUE" line in an .hlsl file.
	struct ShaderAnnotation
	{
		std::string EntryPoint;
		ShaderType Stage = ShaderType::Invalid;
		std::vector<std::string> Defines;
		uint32_t Line = 0;
	};

	class ShaderAnnotationParser
	{
	public:
		// Reads every @vs/@ps/@cs annotation in the file. Errors are appended as "file(line): error: ..." lines.
		static bool ParseFile(const std::string& path, std::vector<ShaderAnnotation>& outAnnotations, std::string& outErrors);

		// Returns nullptr if no annotation has this entry point.
		static const ShaderAnnotation* Find(const std::vector<ShaderAnnotation>& annotations, const std::string& entryPoint);
	};
}
