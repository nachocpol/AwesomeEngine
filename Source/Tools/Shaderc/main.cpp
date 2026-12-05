#include "Shaderc.h"

#include <cstdio>

int main(int argc, char** argv)
{
	// Unbuffered so stdout and stderr lines stay in order when the build log captures both
	setvbuf(stdout, nullptr, _IONBF, 0);

	Shaderc shaderc;
	if (!shaderc.ParseCommandLine(argc, argv))
	{
		return 1;
	}
	return shaderc.Run();
}
