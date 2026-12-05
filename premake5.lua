workspace "AwesomeSolution"
	configurations { "Debug", "Release"}
	platforms "x64"
	systemversion "10.0.26100.0"
	staticruntime "on"

filter { "platforms:x64" }
	defines 
	{ 
		"PLATFORM_WINDOWS",
		"USE_PIX" 
	}
	disablewarnings 
	{
		"4006",
		"4221"
	}
	includedirs 
	{
		"Source",
		"Source/Graphics/Shaders",
		"Depen/agility_sdk/include",
		"Depen/JSON",
		"Depen/TinyObj",
		"Depen/GLM",
		"Depen/STB",
		"Depen/tinyobj",
		"Depen/WinPixEventRuntime/Include",
		"Depen/dxc/inc"
	}
	libdirs
	{
		"Depen/WinPixEventRuntime/bin/x64",
		"Depen/dxc/lib/x64"
	}
	links
	{
		"WinPixEventRuntime",
		"dxcompiler",
		"dxil"
	}
	files
	{
	}


filter {"configurations:Debug"}
	defines
	{
		"DEBUG"
	}

filter {"configurations:Release"}
	defines
	{
		"NDEBUG"
	}

project "Core"
	kind "StaticLib"
	language "C++"
	location "Temp/VSFiles"
	targetdir "Build/%{cfg.platform}/%{cfg.buildcfg}"
	files
	{
		"Source/Core/**.h",
		"Source/Core/**.cpp"
	}
	filter "configurations:Debug"
		symbols "On"
	
	filter "configurations:Release"
		optimize "On"

project "Graphics"
	kind "StaticLib"
	language "C++"
	location "Temp/VSFiles"
	targetdir "Build/%{cfg.platform}/%{cfg.buildcfg}"
	files
	{
		"Source/Graphics/**.h",
		"Source/Graphics/**.cpp"
	}
	includedirs
	{		
	}
	filter "configurations:Debug"
		symbols "On"
		links
		{
			"Core"
		}
	filter "configurations:Release"
		optimize "On"
		links
		{
			"Core"
		}

-- Offline shader compiler, run by the projects that use the engine to build their shader blobs
project "Shaderc"
	kind "ConsoleApp"
	language "C++"
	cppdialect "C++17"
	location "Temp/VSFiles"
	targetdir "Build/%{cfg.platform}/%{cfg.buildcfg}"
	files
	{
		"Source/Tools/Shaderc/**.h",
		"Source/Tools/Shaderc/**.cpp"
	}
	links
	{
		"Core",
		"Graphics"
	}
	postbuildcommands
	{
		'{COPYFILE} "..\\..\\Depen\\dxc\\bin\\x64\\dxcompiler.dll" "%{cfg.targetdir}/"'
	}
	filter "configurations:Debug"
		symbols "On"
	filter "configurations:Release"
		optimize "On"