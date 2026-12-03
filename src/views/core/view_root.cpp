#include "gui.hpp"
#include "lua/lua_manager.hpp"
#include "services/gui/gui_service.hpp"
#include "views/view.hpp"

#include <algorithm>
#include <imgui.h>
#include <imgui_internal.h>

namespace big
{
	void view::root()
	{
		ImGuiIO& io             = ImGui::GetIO();
		static bool first_frame = true;

		// --- Content-Aware Initial Sizing (Only on first load) ---
		if (first_frame)
		{
			first_frame      = false;
			float nav_height = 30.f;
			if (g_gui_service)
			{
				for (const auto& pair : g_gui_service->get_navigation())
				{
					if (pair.first == tabs::PLAYER || pair.first == tabs::DEBUG)
					{
						continue;
					}
					nav_height += 28.f + 24.f;
				}
			}

			float default_w = 1200.f * g.window.gui_scale;
			float default_h = 120.f + 6.f + std::max(nav_height, 800.f) + 16.f;

			panel_size = ImVec2(default_w, default_h);
			panel_min  = ImVec2(1200.f, 900.f);
			panel_pos  = ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f);
		}

		ImGui::SetNextWindowSize(panel_size, ImGuiCond_FirstUseEver);
		ImGui::SetNextWindowSizeConstraints(panel_min, ImVec2(FLT_MAX, FLT_MAX));
		ImGui::SetNextWindowPos(panel_pos, ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));

		const ImGuiWindowFlags host_flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings;

		// Keep rounding on the main window
		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f);

		// REMOVED WindowPadding here so the header is edge-to-edge
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));

		if (ImGui::Begin("##chronix_host", nullptr, host_flags))
		{
			const float gap       = 6.f;
			const float sidebar_w = 315.f * g.window.gui_scale;

			// 1. Draw Header (Edge to Edge)
			view::heading();

			// 2. Calculate exact remaining body height
			const float remaining_h = ImGui::GetContentRegionAvail().y - gap;

			// Add a little padding for the bottom/left/right of the body panels
			ImGui::SetCursorPos(ImVec2(6.f, 120.f + gap));

			// 3. Push Theme Colors
			ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(g.window.background_color));
			ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(g.window.frame_color));

			// Sidebar
			ImGui::BeginChild("##sidebar_col", ImVec2(sidebar_w, remaining_h - 6.f), true, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
			view::navigation();
			ImGui::EndChild();

			ImGui::SameLine(0, gap);

			// Content
			ImGui::BeginChild("##content_col", ImVec2(0, remaining_h - 6.f), true);
			view::players();
			view::active_view();
			ImGui::EndChild();

			ImGui::PopStyleColor(2);
		}
		ImGui::End();
		ImGui::PopStyleVar(2);

		debug::main();

		if (g_lua_manager)
		{
			g_lua_manager->draw_independent_gui();
		}

		if (g.window.demo)
		{
			ImGui::ShowDemoWindow(&g.window.demo);
		}
	}
}