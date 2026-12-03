#include "services/gui/gui_service.hpp"
#include "views/view.hpp"

#include <imgui.h>

namespace big
{
	void view::navigation()
	{
		// No Begin/End here! This draws directly into the ##sidebar_col child.
		// We add a small padding so it doesn't touch the edges.
		ImGui::Dummy(ImVec2(0, 4));
		ImGui::Indent(4.f);

		g_gui_service->reset_nav_size();
		for (std::pair<tabs, navigation_struct> nav_item : g_gui_service->get_navigation())
		{
			switch (nav_item.first)
			{
			case tabs::PLAYER:
			case tabs::DEBUG: continue;
			default: components::nav_item(nav_item, 0);
			}
			ImGui::Separator();
		}

		ImGui::Unindent(4.f);
	}
}