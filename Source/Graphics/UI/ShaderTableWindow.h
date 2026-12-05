#pragma once

#include "Graphics/ShaderLibrary.h"
#include "IMGUI/imgui.h"

#include <functional>

namespace Graphics
{
	namespace UI
	{
		// ImGui window listing every shader in the library, with its log and per-shader reload.
		class ShaderTableWindow
		{
		public:
			ShaderTableWindow();

			// onReload is called with the library index of each shader the user asks to reload.
			void Draw(const ShaderLibrary& library, const std::function<void(size_t)>& onReload);

		private:
			bool PassesFilter(const ShaderEntry& entry) const;

			ImGuiTextFilter m_Filter;
			int m_SelectedIndex;
		};
	}
}
