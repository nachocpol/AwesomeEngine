#include "Graphics/UI/ShaderTableWindow.h"

#include <string>
#include <vector>

namespace Graphics
{
	namespace UI
	{
		static const char* StageName(ShaderType type)
		{
			switch (type)
			{
				case ShaderType::Vertex: return "VS";
				case ShaderType::Pixel: return "PS";
				case ShaderType::Compute: return "CS";
				default: return "?";
			}
		}

		static ImVec4 StatusColor(ShaderStatus status)
		{
			switch (status)
			{
				case ShaderStatus::Error: return ImVec4(1.0f, 0.35f, 0.35f, 1.0f);
				case ShaderStatus::Stale:
				case ShaderStatus::Warnings: return ImVec4(1.0f, 0.8f, 0.3f, 1.0f);
				default: return ImVec4(0.5f, 0.9f, 0.5f, 1.0f);
			}
		}

		ShaderTableWindow::ShaderTableWindow()
			: m_SelectedIndex(-1)
		{
		}

		void ShaderTableWindow::Draw(const ShaderLibrary& library, const std::function<void(size_t)>& onReload)
		{
			ImGui::SetNextWindowSize(ImVec2(900.0f, 400.0f), ImGuiCond_FirstUseEver);
			ImGui::SetNextWindowCollapsed(true, ImGuiCond_FirstUseEver);
			if (!ImGui::Begin("Shaders"))
			{
				ImGui::End();
				return;
			}

			const std::deque<ShaderEntry>& entries = library.GetEntries();

			size_t errorCount = 0;
			for (const ShaderEntry& entry : entries)
			{
				errorCount += (entry.Status == ShaderStatus::Error) ? 1 : 0;
			}

			// Collected first and run after the table, so a reload never changes the rows being drawn
			std::vector<size_t> toReload;

			m_Filter.Draw("Filter (inc,-exc)", 250.0f);
			ImGui::SameLine();
			if (ImGui::Button("Reload all"))
			{
				for (size_t i = 0; i < entries.size(); ++i)
				{
					if (PassesFilter(entries[i]))
					{
						toReload.push_back(i);
					}
				}
			}
			ImGui::SetItemTooltip("Reloads every row that matches the filter");
			ImGui::SameLine();
			if (ImGui::Button("Reload failed"))
			{
				for (size_t i = 0; i < entries.size(); ++i)
				{
					if (entries[i].Status == ShaderStatus::Error && PassesFilter(entries[i]))
					{
						toReload.push_back(i);
					}
				}
			}
			ImGui::SetItemTooltip("Reloads the failed rows that match the filter");
			ImGui::SameLine();
			ImGui::Text("%zu shaders, %zu failed", entries.size(), errorCount);

			const ImGuiTableFlags tableFlags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit;
			float tableHeight = ImGui::GetContentRegionAvail().y * 0.6f;
			if (ImGui::BeginTable("ShaderEntries", 9, tableFlags, ImVec2(0.0f, tableHeight)))
			{
				// The reload button and blob name stay put while the rest scrolls sideways
				ImGui::TableSetupScrollFreeze(2, 1);
				ImGui::TableSetupColumn("");
				ImGui::TableSetupColumn("Blob");
				ImGui::TableSetupColumn("Source");
				ImGui::TableSetupColumn("Stage");
				ImGui::TableSetupColumn("Defines");
				ImGui::TableSetupColumn("Opt");
				ImGui::TableSetupColumn("Origin");
				ImGui::TableSetupColumn("Status");
				ImGui::TableSetupColumn("Time (ms)");
				ImGui::TableHeadersRow();

				for (size_t i = 0; i < entries.size(); ++i)
				{
					const ShaderEntry& entry = entries[i];
					if (!PassesFilter(entry))
					{
						continue;
					}

					ImGui::PushID((int)i);
					ImGui::TableNextRow();

					ImGui::TableNextColumn();
					if (ImGui::SmallButton("Reload"))
					{
						toReload.push_back(i);
						m_SelectedIndex = (int)i;
					}

					// The blob name cell selects the whole row, to show its log below
					ImGui::TableNextColumn();
					bool selected = (m_SelectedIndex == (int)i);
					if (ImGui::Selectable(entry.BlobName.c_str(), selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap))
					{
						m_SelectedIndex = (int)i;
					}

					ImGui::TableNextColumn();
					ImGui::TextUnformatted(entry.Desc.ShaderPath.c_str());

					ImGui::TableNextColumn();
					ImGui::TextUnformatted(StageName(entry.Desc.Type));

					ImGui::TableNextColumn();
					std::string defines;
					for (const std::string& define : entry.Annotation.Defines)
					{
						defines += (defines.empty() ? "" : " ") + define;
					}
					ImGui::TextUnformatted(defines.c_str());

					ImGui::TableNextColumn();
					ImGui::TextUnformatted(ToString(entry.Settings.OptLevel));

					ImGui::TableNextColumn();
					ImGui::TextUnformatted(ToString(entry.Origin));

					ImGui::TableNextColumn();
					ImGui::TextColored(StatusColor(entry.Status), "%s", ToString(entry.Status));

					ImGui::TableNextColumn();
					ImGui::Text("%.1f", entry.LoadTimeMs);

					ImGui::PopID();
				}
				ImGui::EndTable();
			}

			// Log of the selected row
			ImGui::Separator();
			if (m_SelectedIndex >= 0 && m_SelectedIndex < (int)entries.size())
			{
				const ShaderEntry& entry = entries[m_SelectedIndex];
				ImGui::Text("Log: %s", entry.BlobName.c_str());
				if (ImGui::BeginChild("ShaderLog", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar))
				{
					ImGui::TextUnformatted(entry.Log.empty() ? "(empty)" : entry.Log.c_str());
				}
				ImGui::EndChild();
			}
			else
			{
				ImGui::TextDisabled("Select a row to see its log");
			}

			ImGui::End();

			for (size_t index : toReload)
			{
				onReload(index);
			}
		}

		bool ShaderTableWindow::PassesFilter(const ShaderEntry& entry) const
		{
			// One string for both, so an exclusion like "-terrain" applies to the blob name and the path together
			std::string text = entry.BlobName + " " + entry.Desc.ShaderPath;
			return m_Filter.PassFilter(text.c_str());
		}
	}
}
