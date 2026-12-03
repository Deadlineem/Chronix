#include "views/view.hpp"

#include "lua/lua_manager.hpp"
#include "pointers.hpp"
#include "services/gui/gui_service.hpp"
#include "services/translation_service/translation_service.hpp"

#include <imgui.h>

namespace big
{
	void view::active_view()
	{
		const auto selected = g_gui_service->get_selected();

		if (selected->func == nullptr && (g_lua_manager && !g_lua_manager->has_gui_to_draw(selected->hash)))
		{
			return;
		}

		const char* key = nullptr;
		if (key = g_translation_service.get_translation(selected->hash).data(); !key)
		{
			key = selected->name;
		}

		ImGui::Dummy(ImVec2(0, 4));
		ImGui::Indent(8.f);

		components::title(key);
		ImGui::Separator();
		ImGui::Dummy(ImVec2(0, 4));

		if (selected->func)
		{
			selected->func();

			if (g_lua_manager && g_lua_manager->has_gui_to_draw(selected->hash))
			{
				ImGui::Separator();
			}
		}

		if (g_lua_manager)
		{
			g_lua_manager->draw_gui(selected->hash);
		}

		ImGui::Unindent(8.f);
	}
}