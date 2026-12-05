#include "natives.hpp"
#include "services/outfit/outfit_service.hpp"
#include "util/outfit.hpp"
#include "util/ped.hpp"
#include "views/view.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <imgui_internal.h>
#include <sstream>
#include <string>
#include <vector>

namespace big
{

	static bool s_outfit_user_moved = false; // true once the user has dragged the panel
	static ImVec2 s_outfit_pos      = ImVec2(0.f, 0.f);

	static outfit::components_t s_components;
	static outfit::props_t s_props;

	static std::vector<std::string> s_saved_outfits;
	static std::atomic<bool> s_outfits_dirty{true};
	static std::chrono::steady_clock::time_point s_last_refresh{};
	static int s_selected_index         = -1;
	static char s_outfit_name[MAX_PATH] = {};

	static folder& saved_outfit_folder()
	{
		static folder f = g_file_manager.get_project_folder("saved_outfits");
		return f;
	}

	// Rescans the saved outfit folder at most once a second (or when something changed),
	// instead of hitting the disk every single frame.
	static void refresh_saved_outfits()
	{
		const auto now = std::chrono::steady_clock::now();
		if (!s_outfits_dirty.exchange(false) && (now - s_last_refresh) < std::chrono::seconds(1))
		{
			return;
		}
		s_last_refresh = now;

		s_saved_outfits.clear();
		std::error_code ec;
		for (const auto& entry : std::filesystem::directory_iterator(saved_outfit_folder().get_path(), ec))
		{
			if (entry.path().extension() == ".json")
			{
				s_saved_outfits.push_back(entry.path().filename().generic_string());
			}
		}
		std::sort(s_saved_outfits.begin(), s_saved_outfits.end());

		if (s_selected_index >= (int)s_saved_outfits.size())
		{
			s_selected_index = (int)s_saved_outfits.size() - 1;
		}
	}

	// ------------------------------------------------------------------
	// Small themed widgets (same colour source as nav_button)
	// ------------------------------------------------------------------

	static void caption(const char* text)
	{
		ImVec4 c = ImGui::ColorConvertU32ToFloat4(g.window.text_color);
		c.w      = 0.6f;
		ImGui::PushStyleColor(ImGuiCol_Text, c);
		ImGui::TextUnformatted(text);
		ImGui::PopStyleColor();
	}

	static bool themed_button(const char* label, float width)
	{
		const ImVec4 b = ImGui::ColorConvertU32ToFloat4(g.window.button_color);
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(b.x, b.y, b.z, 0.25f));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(b.x, b.y, b.z, 0.50f));
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, b);
		ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(g.window.text_color));
		ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f * g.window.gui_scale);
		const bool pressed = ImGui::Button(label, ImVec2(width, 30.f * g.window.gui_scale));
		ImGui::PopStyleVar();
		ImGui::PopStyleColor(4);
		return pressed;
	}

	// Button that runs its action on the fiber pool (what components::button does).
	template<typename Fn>
	static void action_button(const char* label, float width, Fn&& fn)
	{
		if (themed_button(label, width))
		{
			g_fiber_pool->queue_job(std::forward<Fn>(fn));
		}
	}

	struct item_cols
	{
		float label_w;
		float col_w;
		float x2;
	};

	static item_cols calc_cols()
	{
		const float avail   = ImGui::GetContentRegionAvail().x;
		const float spacing = ImGui::GetStyle().ItemSpacing.x;
		const float label_w = avail * 0.34f;
		const float col_w   = (avail - label_w - spacing) * 0.5f;
		return {label_w, col_w, label_w + col_w + spacing};
	}

	// One row per outfit item: label | drawable | texture
	template<typename Items, typename OnDrawable, typename OnTexture>
	static void item_rows(Items& items, int bound_min, OnDrawable on_drawable, OnTexture on_texture)
	{
		const auto cols = calc_cols();

		caption("Item");
		ImGui::SameLine(cols.label_w);
		caption("Drawable");
		ImGui::SameLine(cols.x2);
		caption("Texture");

		for (auto& item : items)
		{
			ImGui::PushID(item.id);

			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted(std::format("{}", item.label).c_str());

			ImGui::SameLine(cols.label_w);
			ImGui::SetNextItemWidth(cols.col_w);
			if (ImGui::InputInt("##drawable", &item.drawable_id))
			{
				outfit::check_bounds_drawable(&item, bound_min); // the game crashes if we feed it out-of-bounds values too fast
				on_drawable(item);
			}
			if (ImGui::IsItemHovered())
			{
				ImGui::SetTooltip("%d - %d", bound_min, item.drawable_id_max);
			}

			ImGui::SameLine(cols.x2);
			ImGui::SetNextItemWidth(cols.col_w);
			if (ImGui::InputInt("##texture", &item.texture_id))
			{
				outfit::check_bounds_texture(&item, bound_min);
				on_texture(item);
			}
			if (ImGui::IsItemHovered())
			{
				ImGui::SetTooltip("%d - %d", bound_min, item.texture_id_max);
			}

			ImGui::PopID();
		}
	}

	// ------------------------------------------------------------------
	// View
	// ------------------------------------------------------------------

	void view::outfit_editor()
	{
		ImGuiIO& io             = ImGui::GetIO();
		const ImGuiStyle& style = ImGui::GetStyle();

		const float scale    = g.window.gui_scale;
		const float gap      = 8.f;
		const float pad      = 10.f;
		const float header_h = 30.f * scale;
		const float margin   = 20.f;

		// ---- Dock: right edge of the main menu, top aligned (same anchor as the player list) ----
		ImVec2 docked_pos(io.DisplaySize.x - margin - 315.f * scale, margin);
		ImGuiWindow* host = ImGui::FindWindowByName("##chronix_host");
		if (host)
		{
			docked_pos = ImVec2(host->Pos.x + host->Size.x + gap, host->Pos.y);
		}

		// Width adapts to the room left of the screen edge so it stays next to the menu
		// instead of sliding over it (never narrower than the player list, never wider than 420).
		const float room  = io.DisplaySize.x - docked_pos.x - margin;
		const float width = std::clamp(room, 315.f * scale, 420.f * scale);

		// If the player list is docked to the right of the menu too, sit directly below it
		// so the two panels don't cover each other.
		if (host)
		{
			ImGuiWindow* players_win = ImGui::FindWindowByName("##chronix_players");
			if (players_win && (players_win->Active || players_win->WasActive)
			    && players_win->Pos.x >= host->Pos.x + host->Size.x - 1.f)
			{
				docked_pos.y = players_win->Pos.y + players_win->Size.y + gap;
			}
		}

		ImVec2 pos = s_outfit_user_moved ? s_outfit_pos : docked_pos;
		pos.x      = std::clamp(pos.x, 0.f, std::max(0.f, io.DisplaySize.x - width));
		pos.y      = std::clamp(pos.y, 0.f, std::max(0.f, io.DisplaySize.y - header_h - 40.f));

		const float max_h = std::max(header_h + 120.f, io.DisplaySize.y - pos.y - margin);
		const float h     = std::min(680.f * scale, max_h);

		ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
		ImGui::SetNextWindowSize(ImVec2(width, h), ImGuiCond_Always);

		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings;

		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::ColorConvertU32ToFloat4(g.window.background_color));
		ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(g.window.frame_color));

		if (ImGui::Begin("##chronix_outfit_editor", nullptr, flags))
		{
			// ---------------- Header (drag handle) ----------------
			const ImVec2 hdr_min = ImGui::GetCursorScreenPos();
			const float hdr_w    = ImGui::GetContentRegionAvail().x;

			ImGui::InvisibleButton("##outfit_drag", ImVec2(hdr_w, header_h));
			const bool hdr_hovered = ImGui::IsItemHovered();
			const bool hdr_active  = ImGui::IsItemActive();

			if (hdr_hovered || hdr_active)
			{
				ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
			}
			if (hdr_active && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.f))
			{
				s_outfit_pos        = ImVec2(pos.x + io.MouseDelta.x, pos.y + io.MouseDelta.y);
				s_outfit_user_moved = true;
			}
			if (hdr_hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
			{
				s_outfit_user_moved = false; // snap back to the menu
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

			const float grip_x = hdr_min.x + 6.f;
			const float grip_y = hdr_min.y + header_h * 0.5f - 6.f;
			for (int c = 0; c < 2; c++)
			{
				for (int r = 0; r < 3; r++)
				{
					dl->AddCircleFilled(ImVec2(grip_x + c * 5.f, grip_y + r * 6.f), 1.5f, grip_u32);
				}
			}

			dl->AddText(ImVec2(hdr_min.x + 24.f, text_y), text_u32, "Outfit Editor");
			dl->AddLine(ImVec2(hdr_min.x, hdr_min.y + header_h),
			    ImVec2(hdr_min.x + hdr_w, hdr_min.y + header_h),
			    ImGui::GetColorU32(ImVec4(text_col.x, text_col.y, text_col.z, 0.15f)));

			// ---------------- Body (scrolls) ----------------
			ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, ImVec4(0.f, 0.f, 0.f, 0.f));
			ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f * scale);
			if (ImGui::BeginChild("##outfit_body", ImVec2(0.f, 0.f), false, ImGuiWindowFlags_NoBackground))
			{
				refresh_saved_outfits();

				// keep the editor's values in sync with the ped
				g_fiber_pool->queue_job([] {
					for (auto& item : s_components.items)
					{
						item.drawable_id     = PED::GET_PED_DRAWABLE_VARIATION(self::ped, item.id);
						item.drawable_id_max = PED::GET_NUMBER_OF_PED_DRAWABLE_VARIATIONS(self::ped, item.id) - 1;

						item.texture_id = PED::GET_PED_TEXTURE_VARIATION(self::ped, item.id);
						item.texture_id_max = PED::GET_NUMBER_OF_PED_TEXTURE_VARIATIONS(self::ped, item.id, item.drawable_id) - 1;
					}

					for (auto& item : s_props.items)
					{
						item.drawable_id     = PED::GET_PED_PROP_INDEX(self::ped, item.id, 1);
						item.drawable_id_max = PED::GET_NUMBER_OF_PED_PROP_DRAWABLE_VARIATIONS(self::ped, item.id) - 1;

						item.texture_id = PED::GET_PED_PROP_TEXTURE_INDEX(self::ped, item.id);
						item.texture_id_max = PED::GET_NUMBER_OF_PED_PROP_TEXTURE_VARIATIONS(self::ped, item.id, item.drawable_id) - 1;
					}
				});

				const float avail   = ImGui::GetContentRegionAvail().x;
				const float spacing = style.ItemSpacing.x;
				const float half_w  = (avail - spacing) * 0.5f;
				const float third_w = (avail - spacing * 2.f) / 3.f;

				// ---------------- Quick actions ----------------
				caption("QUICK ACTIONS");

				action_button("OUTFIT_RANDOM_COMPONENT"_T.data(), half_w, [] {
					ped::set_ped_random_component_variation(self::ped);
				});
				ImGui::SameLine();
				action_button("OUTFIT_DEFAULT_COMPONENT"_T.data(), half_w, [] {
					PED::SET_PED_DEFAULT_COMPONENT_VARIATION(self::ped);
				});

				action_button("OUTFIT_RANDOM_PROPS"_T.data(), half_w, [] {
					PED::SET_PED_RANDOM_PROPS(self::ped);
				});
				ImGui::SameLine();
				action_button("OUTFIT_CLEAR_PROPS"_T.data(), half_w, [] {
					PED::CLEAR_ALL_PED_PROPS(self::ped, 1);
				});

				// Export: build the string and set the clipboard here on the render thread
				if (themed_button("EXPORT_TO_CLIPBOARD"_T.data(), half_w))
				{
					std::stringstream ss;
					for (auto& item : s_components.items)
					{
						ss << item.id << " " << item.drawable_id << " " << item.texture_id << " ";
					}
					for (auto& item : s_props.items)
					{
						ss << item.id << " " << item.drawable_id << " " << item.texture_id << " ";
					}
					ImGui::SetClipboardText(ss.str().c_str());

					g_fiber_pool->queue_job([] {
						g_notification_service.push_success("OUTFIT"_T.data(), "EXPORT_TO_CLIPBOARD"_T.data());
					});
				}
				ImGui::SameLine();

				// Import: read the clipboard here on the render thread, apply on the fiber pool
				if (themed_button("IMPORT_FROM_CLIPBOARD"_T.data(), half_w))
				{
					const char* clip      = ImGui::GetClipboardText();
					std::string clip_text = clip ? clip : "";

					g_fiber_pool->queue_job([clip_text] {
						std::stringstream ss(clip_text);
						for (auto& item : s_components.items)
						{
							int id          = 0;
							int drawable_id = 0;
							int texture_id  = 0;
							ss >> id;
							ss >> drawable_id;
							ss >> texture_id;
							PED::SET_PED_COMPONENT_VARIATION(self::ped, id, drawable_id, texture_id, PED::GET_PED_PALETTE_VARIATION(self::ped, id));
						}
						for (auto& item : s_props.items)
						{
							int id          = 0;
							int drawable_id = 0;
							int texture_id  = 0;
							ss >> id;
							ss >> drawable_id;
							ss >> texture_id;
							if (drawable_id == -1)
							{
								PED::CLEAR_PED_PROP(self::ped, id, 1);
							}
							else
							{
								PED::SET_PED_PROP_INDEX(self::ped, id, drawable_id, texture_id, TRUE, 1);
								if (id == 0)
								{
									// Prevent ped from taking helmet off.
									PED::SET_PED_HELMET_PROP_INDEX(self::ped, drawable_id, 0);
									PED::SET_PED_HELMET_TEXTURE_INDEX(self::ped, texture_id);
									PED::SET_PED_CONFIG_FLAG(self::ped, 34, true);
									if (!PED::IS_PED_ON_ANY_BIKE(self::ped))
									{
										PED::SET_PED_CONFIG_FLAG(self::ped, 36, true);
									}
								}
							}
						}
					});
				}

				components::command_checkbox<"previewcam">();

				ImGui::Spacing();

				// ---------------- Clothing / Accessories ----------------
				if (ImGui::BeginTabBar("OutfitTabs"))
				{
					if (ImGui::BeginTabItem("Clothing"))
					{
						item_rows(
						    s_components.items,
						    0,
						    [](const auto& item) {
							    g_fiber_pool->queue_job([item] {
								    PED::SET_PED_COMPONENT_VARIATION(self::ped, item.id, item.drawable_id, 0, PED::GET_PED_PALETTE_VARIATION(self::ped, item.id));
							    });
						    },
						    [](const auto& item) {
							    g_fiber_pool->queue_job([item] {
								    PED::SET_PED_COMPONENT_VARIATION(self::ped, item.id, item.drawable_id, item.texture_id, PED::GET_PED_PALETTE_VARIATION(self::ped, item.id));
							    });
						    });
						ImGui::EndTabItem();
					}

					if (ImGui::BeginTabItem("Accessories"))
					{
						item_rows(
						    s_props.items,
						    -1,
						    [](const auto& item) {
							    g_fiber_pool->queue_job([item] {
								    if (item.drawable_id == -1)
								    {
									    PED::CLEAR_PED_PROP(self::ped, item.id, 1);
								    }
								    else
								    {
									    PED::SET_PED_PROP_INDEX(self::ped, item.id, item.drawable_id, 0, TRUE, 1);
								    }
							    });
						    },
						    [](const auto& item) {
							    g_fiber_pool->queue_job([item] {
								    PED::SET_PED_PROP_INDEX(self::ped, item.id, item.drawable_id, item.texture_id, TRUE, 1);
							    });
						    });
						ImGui::EndTabItem();
					}

					ImGui::EndTabBar();
				}

				ImGui::Spacing();
				ImGui::Separator();
				ImGui::Spacing();

				// ---------------- Saved outfits ----------------
				caption("SAVED OUTFITS");

				ImGui::SetNextItemWidth(avail);
				ImGui::InputTextWithHint("##outfit_name", "Outfit name", s_outfit_name, sizeof(s_outfit_name));
				if (ImGui::IsItemActive())
				{
					g.self.hud.typing = TYPING_TICKS;
				}

				if (themed_button("OUTFIT_SAVE_CURRENT"_T.data(), third_w))
				{
					std::string base = s_outfit_name;
					if (base.empty())
					{
						base = "outfit";
					}

					g_fiber_pool->queue_job([base] {
						size_t index    = 0;
						std::string str = base;
						while (saved_outfit_folder().get_file(str + ".json").exists())
						{
							str = std::format("{}({})", base, ++index);
						}

						outfit_service::save_outfit(str + ".json");
						s_outfits_dirty = true;
					});
				}
				ImGui::SameLine();

				const bool has_selection = s_selected_index >= 0 && s_selected_index < (int)s_saved_outfits.size();

				ImGui::BeginDisabled(!has_selection);
				if (themed_button("OUTFIT_APPLY_SELECTED"_T.data(), third_w) && has_selection)
				{
					const std::string file = s_saved_outfits[s_selected_index];
					g_fiber_pool->queue_job([file] {
						try
						{
							std::ifstream i(saved_outfit_folder().get_file(file).get_path());
							nlohmann::json j;
							i >> j;
							outfit_service::apply_outfit(j, true);
						}
						catch (...)
						{
						}
					});
				}
				ImGui::SameLine();
				if (themed_button("OUTFIT_DELETE_SELECTED"_T.data(), third_w) && has_selection)
				{
					const std::string file = s_saved_outfits[s_selected_index];
					g_fiber_pool->queue_job([file] {
						std::error_code ec;
						std::filesystem::remove(saved_outfit_folder().get_file(file).get_path(), ec);
						s_outfits_dirty = true;
					});
				}
				ImGui::EndDisabled();

				// saved outfit list
				if (ImGui::BeginChild("##saved_outfits", ImVec2(0.f, 150.f * scale), true))
				{
					for (int i = 0; i < (int)s_saved_outfits.size(); i++)
					{
						std::string display = s_saved_outfits[i];
						if (display.size() > 5 && display.compare(display.size() - 5, 5, ".json") == 0)
						{
							display.resize(display.size() - 5);
						}

						if (ImGui::Selectable(display.c_str(), s_selected_index == i))
						{
							s_selected_index = i;
						}
					}
				}
				ImGui::EndChild();

				ImGui::Spacing();

				// ---------------- Persist outfit ----------------
				caption("PERSIST");

				ImGui::BeginDisabled(!has_selection);
				if (themed_button("VIEW_SELF_OUTFIT_SET_PERSIST_OUTFIT"_T.data(), half_w) && has_selection)
				{
					g.self.persist_outfit = s_saved_outfits[s_selected_index];
				}
				ImGui::EndDisabled();
				ImGui::SameLine();
				if (themed_button("VIEW_SELF_OUTFIT_CLEAR_PERSIST_OUTFIT"_T.data(), half_w))
				{
					g.self.persist_outfit.clear();
				}

				ImGui::Checkbox("VIEW_SELF_OUTFIT_DISABLE_DURING_MISSIONS"_T.data(), &g.self.persist_outfits_mis);
				ImGui::TextWrapped("%s: %s", "VIEW_SELF_OUTFIT_CURRENT_PERSISTED_OUTFIT"_T.data(), g.self.persist_outfit.c_str());
			}
			ImGui::EndChild();
			ImGui::PopStyleVar();
			ImGui::PopStyleColor();
		}
		ImGui::End();

		ImGui::PopStyleColor(2);
		ImGui::PopStyleVar(3);
	}
}