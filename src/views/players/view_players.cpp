#include "fonts/fonts.hpp"
#include "natives.hpp"
#include "pointers.hpp"
#include "services/gui/gui_service.hpp"
#include "services/player_database/player_database_service.hpp"
#include "services/players/player_service.hpp"
#include "views/view.hpp"

#define IMGUI_DEFINE_PLACEMENT_NEW
#define IMGUI_DEFINE_MATH_OPERATORS
#include <algorithm>
#include <imgui_internal.h>
#include <string>

namespace big
{
	bool has_scrollbar = false; // kept in case another file references it

	// Player panel placement. Plain data only, so nothing here needs cleanup on unload.
	static bool s_players_user_moved = false; // true once the user has dragged the panel
	static ImVec2 s_players_pos      = ImVec2(0.f, 0.f);

	static constexpr float kPlayerRowHeight = 32.f; // unscaled

	// Themed player row, drawn the same way as components::nav_button:
	// transparent normally, button_color tint on hover, solid button_color when selected,
	// accent bar on the left. Admin / modder / trusted players get a coloured accent + tint.
	static void player_button(const player_ptr& plyr, float btn_width)
	{
		if (plyr == nullptr || !plyr->is_valid())
		{
			return;
		}

		ImGuiWindow* window = ImGui::GetCurrentWindow();
		if (window->SkipItems)
		{
			return;
		}

		const bool selected_player = plyr == g_player_service->get_selected();

		// ---- status colour (admin > modder > trusted) ----
		bool has_status = false;
		ImVec4 status_col(0.f, 0.f, 0.f, 1.f);
		if (plyr->is_admin)
		{
			status_col = ImVec4(1.f, 0.67f, 0.f, 1.f);
			has_status = true;
		}
		else if (plyr->is_modder)
		{
			status_col = ImVec4(1.f, 0.1f, 0.1f, 1.f);
			has_status = true;
		}
		else if (plyr->is_trusted)
		{
			status_col = ImVec4(0.f, 0.67f, 0.1f, 1.f);
			has_status = true;
		}

		// ---- icons string ----
		std::string player_icons;
		if (plyr->is_host())
		{
			player_icons += FONT_ICON_HOST;
		}
		if (plyr->is_friend())
		{
			player_icons += FONT_ICON_FRIEND;
		}
		if (const auto ped = plyr->get_ped(); (ped != nullptr
		        && (ped->m_ped_task_flag & (uint8_t)ePedTask::TASK_DRIVING
		            || PLAYER::IS_REMOTE_PLAYER_IN_NON_CLONED_VEHICLE(plyr->id()))))
		{
			player_icons += FONT_ICON_VEHICLE;
		}

		const char* icons_begin = player_icons.c_str();
		const char* icons_end   = icons_begin + player_icons.size();

		const float scale = g.window.gui_scale;
		const float row_h = kPlayerRowHeight * scale;

		// ---- layout ----
		ImGui::PushID(plyr->id());
		const ImGuiID id = window->GetID("##player_row");
		const ImVec2 pos = window->DC.CursorPos;
		const ImRect bb(pos, ImVec2(pos.x + btn_width, pos.y + row_h));

		ImGui::ItemSize(bb, ImGui::GetStyle().FramePadding.y);
		if (!ImGui::ItemAdd(bb, id))
		{
			ImGui::PopID();
			return;
		}

		bool hovered = false, held = false;
		const bool pressed = ImGui::ButtonBehavior(bb, id, &hovered, &held);

		// ---- colours (same source as nav_button) ----
		const ImU32 button_u32  = g.window.button_color;
		const ImVec4 button_vec = ImGui::ColorConvertU32ToFloat4(button_u32);
		const ImU32 text_u32    = g.window.text_color;
		const ImVec4 text_vec   = ImGui::ColorConvertU32ToFloat4(text_u32);

		ImU32 bg_col = IM_COL32(0, 0, 0, 0);
		if (selected_player)
		{
			bg_col = button_u32;
		}
		else if (hovered)
		{
			bg_col = has_status ? ImGui::ColorConvertFloat4ToU32(ImVec4(status_col.x, status_col.y, status_col.z, 0.22f)) :
			                      ImGui::ColorConvertFloat4ToU32(ImVec4(button_vec.x, button_vec.y, button_vec.z, 0.12f));
		}
		else if (has_status)
		{
			bg_col = ImGui::ColorConvertFloat4ToU32(ImVec4(status_col.x, status_col.y, status_col.z, 0.12f));
		}

		ImDrawList* dl       = ImGui::GetWindowDrawList();
		const float rounding = 6.0f * scale;

		if ((bg_col >> IM_COL32_A_SHIFT) != 0)
		{
			dl->AddRectFilled(bb.Min, bb.Max, bg_col, rounding);
		}

		// accent bar on the left: status colour if flagged, otherwise text colour when selected
		if (selected_player || has_status)
		{
			const ImU32 bar_col = has_status ? ImGui::ColorConvertFloat4ToU32(status_col) : text_u32;
			const float bar_w   = 4.0f * scale;
			dl->AddRectFilled(bb.Min, ImVec2(bb.Min.x + bar_w, bb.Max.y), bar_col, rounding, ImDrawFlags_RoundCornersLeft);
		}

		// ---- icons (right aligned) ----
		float text_right = bb.Max.x - 8.0f * scale;
		if (!player_icons.empty())
		{
			ImGui::PushFont(g.window.font_icon);
			const ImVec2 icons_size = ImGui::CalcTextSize(icons_begin, icons_end);
			const ImVec2 icons_pos(bb.Max.x - 12.0f * scale - icons_size.x, bb.Min.y + (row_h - icons_size.y) * 0.5f);
			dl->AddText(icons_pos, text_u32, icons_begin, icons_end);
			ImGui::PopFont();

			text_right = icons_pos.x - 6.0f * scale;
		}

		// ---- name (left aligned, vertically centred, clipped before the icons) ----
		const char* name     = plyr->get_name();
		const ImVec2 name_sz = ImGui::CalcTextSize(name);
		const ImVec2 name_pos(bb.Min.x + 16.0f * scale, bb.Min.y + (row_h - name_sz.y) * 0.5f);

		dl->PushClipRect(ImVec2(name_pos.x, bb.Min.y), ImVec2(text_right, bb.Max.y), true);
		dl->AddText(name_pos, text_u32, name);
		dl->PopClipRect();

		// ---- infractions tooltip ----
		if (auto rockstar_id = plyr->get_rockstar_id(); hovered && g_player_database_service->get_player_by_rockstar_id(rockstar_id) != nullptr)
		{
			auto sorted_player = g_player_database_service->get_player_by_rockstar_id(rockstar_id);
			if (!sorted_player->infractions.empty())
			{
				ImGui::BeginTooltip();
				for (auto infraction : sorted_player->infractions)
				{
					ImGui::BulletText(sorted_player->get_infraction_description(infraction));
				}
				ImGui::EndTooltip();
			}
		}

		ImGui::PopID();

		if (pressed)
		{
			g_player_service->set_selected(plyr);
			g_gui_service->set_selected(tabs::PLAYER);
			g.window.switched_view = true;
		}
	}

	// Call this from view::root() AFTER the main host window has ended (not inside a child window).
	void view::players()
	{
		// player count does not include ourself that's why +1
		const auto player_count = g_player_service->players().size() + 1;

		if (!*g_pointers->m_gta.m_is_session_started && player_count < 2)
		{
			return;
		}

		ImGuiIO& io             = ImGui::GetIO();
		const ImGuiStyle& style = ImGui::GetStyle();

		const float scale        = g.window.gui_scale;
		const float width        = 315.f * scale;
		const float gap          = 8.f;
		const float pad          = 8.f;
		const float header_h     = 30.f * scale;
		const float margin       = 20.f; // keep this far from the screen edges
		const float list_spacing = 3.f * scale;

		// ---- Height: fit the content, but never run off the bottom of the screen ----
		const float row_h   = kPlayerRowHeight * scale + list_spacing;
		const float list_h  = row_h * (float)player_count + (player_count > 1 ? (list_spacing * 2.f + 1.f) : 0.f) + 4.f;
		const float total_h = pad * 2.f + header_h + style.ItemSpacing.y + list_h;

		// ---- Position: docked to the right of the main window unless the user moved it ----
		ImVec2 docked_pos(io.DisplaySize.x - width - margin, margin);
		if (ImGuiWindow* host = ImGui::FindWindowByName("##chronix_host"))
		{
			docked_pos = ImVec2(host->Pos.x + host->Size.x + gap, host->Pos.y);
		}

		ImVec2 pos = s_players_user_moved ? s_players_pos : docked_pos;

		// keep it on screen (also handles resolution changes)
		pos.x = std::clamp(pos.x, 0.f, std::max(0.f, io.DisplaySize.x - width));
		pos.y = std::clamp(pos.y, 0.f, std::max(0.f, io.DisplaySize.y - header_h - 40.f));

		const float max_h = std::max(header_h + 80.f, io.DisplaySize.y - pos.y - margin);
		const float h     = std::min(total_h, max_h);
		has_scrollbar     = total_h > h;

		ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
		ImGui::SetNextWindowSize(ImVec2(width, h), ImGuiCond_Always);

		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings;

		// Same look as the rest of the menu
		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::ColorConvertU32ToFloat4(g.window.background_color));
		ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(g.window.frame_color));

		if (ImGui::Begin("##chronix_players", nullptr, flags))
		{
			// ---------------- Header (drag handle) ----------------
			const ImVec2 hdr_min = ImGui::GetCursorScreenPos();
			const float hdr_w    = ImGui::GetContentRegionAvail().x;

			ImGui::InvisibleButton("##players_drag", ImVec2(hdr_w, header_h));
			const bool hdr_hovered = ImGui::IsItemHovered();
			const bool hdr_active  = ImGui::IsItemActive();

			if (hdr_hovered || hdr_active)
			{
				ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
			}

			if (hdr_active && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.f))
			{
				s_players_pos        = ImVec2(pos.x + io.MouseDelta.x, pos.y + io.MouseDelta.y);
				s_players_user_moved = true;
			}

			if (hdr_hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
			{
				s_players_user_moved = false; // snap back to the menu
			}

			if (hdr_hovered && !hdr_active)
			{
				ImGui::SetTooltip("Drag to move.\nDouble-click to snap back to the menu.");
			}

			ImDrawList* dl        = ImGui::GetWindowDrawList();
			const ImVec4 text_col = ImGui::ColorConvertU32ToFloat4(g.window.text_color);
			const ImU32 text_u32  = ImGui::GetColorU32(text_col);
			const ImU32 grip_u32 = ImGui::GetColorU32(ImVec4(text_col.x, text_col.y, text_col.z, hdr_hovered || hdr_active ? 0.9f : 0.45f));
			const float text_y = hdr_min.y + (header_h - ImGui::GetTextLineHeight()) * 0.5f;

			// grip dots (2 x 3)
			const float grip_x = hdr_min.x + 6.f;
			const float grip_y = hdr_min.y + header_h * 0.5f - 6.f;
			for (int c = 0; c < 2; c++)
			{
				for (int r = 0; r < 3; r++)
				{
					dl->AddCircleFilled(ImVec2(grip_x + c * 5.f, grip_y + r * 6.f), 1.5f, grip_u32);
				}
			}

			// title + count badge
			dl->AddText(ImVec2(hdr_min.x + 24.f, text_y), text_u32, "Players");

			const std::string count_str = std::to_string(player_count);
			const ImVec2 count_size     = ImGui::CalcTextSize(count_str.c_str());
			const ImVec2 badge_min(hdr_min.x + hdr_w - count_size.x - 14.f, hdr_min.y + (header_h - count_size.y) * 0.5f - 2.f);
			const ImVec2 badge_max(hdr_min.x + hdr_w, badge_min.y + count_size.y + 4.f);
			dl->AddRectFilled(badge_min, badge_max, ImGui::GetColorU32(ImVec4(text_col.x, text_col.y, text_col.z, 0.12f)), 8.f);
			dl->AddText(ImVec2(badge_min.x + 7.f, badge_min.y + 2.f), text_u32, count_str.c_str());

			// divider under the header
			dl->AddLine(ImVec2(hdr_min.x, hdr_min.y + header_h),
			    ImVec2(hdr_min.x + hdr_w, hdr_min.y + header_h),
			    ImGui::GetColorU32(ImVec4(text_col.x, text_col.y, text_col.z, 0.15f)));

			// ---------------- Player list ----------------
			ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, ImVec4(0.f, 0.f, 0.f, 0.f));
			if (ImGui::BeginChild("##players_list", ImVec2(0.f, 0.f), false, ImGuiWindowFlags_NoBackground))
			{
				ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(style.ItemSpacing.x, list_spacing));
				ImGui::SetScrollX(0);

				const float btn_width = ImGui::GetContentRegionAvail().x;

				player_button(g_player_service->get_self(), btn_width);

				if (player_count > 1)
				{
					ImGui::Separator();
				}

				for (const auto& [_, player] : g_player_service->players())
				{
					player_button(player, btn_width);
				}

				ImGui::PopStyleVar();
			}
			ImGui::EndChild();
			ImGui::PopStyleColor();
		}
		ImGui::End();

		ImGui::PopStyleColor(2);
		ImGui::PopStyleVar(3);
	}
}