#include "gui/components/components.hpp"
#include "pointers.hpp"
#include <imgui.h>
#include <imgui_internal.h>

namespace big
{
	bool components::header_button(const std::string_view text, float xPos, float yPos, const std::string tooltip, float width, float height)
	{
		// Set the button's position
		ImVec2 buttonPosition = ImVec2(xPos * g.window.gui_scale, yPos * g.window.gui_scale); // Custom position
		ImGui::SetCursorPos(buttonPosition);                                                  // Set cursor position

		// Calculate default width and height based on text and scaling
		float textWidth  = ImGui::CalcTextSize(text.data()).x;
		float textHeight = ImGui::CalcTextSize(text.data()).y;

		// Add padding and item spacing to the width and height
		float paddingX = ImGui::GetStyle().FramePadding.x * 0.5 + ImGui::GetStyle().ItemSpacing.x;
		float paddingY = ImGui::GetStyle().FramePadding.y * 0.5 + ImGui::GetStyle().ItemSpacing.y;

		// Default width and height based on text size and padding
		float defaultWidth  = textWidth + paddingX;
		float defaultHeight = textHeight + paddingY;

		// Use the provided width and height if they're not set to the default value (-1.f)
		float buttonWidth  = (width >= 0.f) ? width : defaultWidth;
		float buttonHeight = (height >= 0.f) ? height : defaultHeight;

		// Get the available content region (remaining space)
		ImVec2 contentRegionAvail = ImGui::GetContentRegionAvail();

		// Constrain button size within the content region (don't overflow)
		buttonWidth  = (buttonWidth > contentRegionAvail.x) ? contentRegionAvail.x : buttonWidth;
		buttonHeight = (buttonHeight > contentRegionAvail.y) ? contentRegionAvail.y : buttonHeight;

		// Push custom style settings for the button
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.f, 0.f, 0.f, 0.46f));       // Default color
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.f, 0.f, 0.f, 0.6f)); // Hovered color
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.f, 0.f, 0.f, 0.4f));  // Active color
		ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, {0.5f, 0.5f});           // Align text within button
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {0.f, 0.f});                // Padding around text
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0.f, 0.f});                 // Item spacing
		ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing, {0.f, 0.f});            // Inner spacing

		// Create the button with calculated or provided width and height
		bool result = ImGui::Button(text.data(), {buttonWidth, buttonHeight});

		// Pop the style settings after the button is created
		ImGui::PopStyleVar(4);
		ImGui::PopStyleColor(3);

		// Show tooltip if provided and button is hovered
		if (!tooltip.empty() && ImGui::IsItemHovered())
		{
			ImGui::BeginItemTooltip();
			ImGui::Text(tooltip.c_str()); // Display the custom tooltip text
			ImGui::EndTooltip();
		}

		return result;
	}

	bool components::nav_button(const std::string_view text, const char* icon, bool active)
	{
		ImGuiWindow* window = ImGui::GetCurrentWindow();
		if (window->SkipItems)
		{
			return false;
		}

		ImGuiContext& g         = *GImGui;
		const ImGuiStyle& style = g.Style;
		const ImGuiID id        = window->GetID(text.data());

		const float scale     = big::g.window.gui_scale;
		const float rowHeight = 40.0f * scale;
		const float fullWidth = ImGui::GetContentRegionAvail().x;

		const ImVec2 pos = window->DC.CursorPos;
		const ImRect bb(pos, ImVec2(pos.x + fullWidth, pos.y + rowHeight));

		ImGui::ItemSize(bb, style.FramePadding.y);
		if (!ImGui::ItemAdd(bb, id))
		{
			return false;
		}

		bool hovered = false, held = false;
		bool pressed = ImGui::ButtonBehavior(bb, id, &hovered, &held);

		ImDrawList* dl = ImGui::GetWindowDrawList();

		const ImU32 bgColor     = big::g.window.background_color;
		const ImVec4 bgColorVec = ImGui::ColorConvertU32ToFloat4(bgColor);
		const ImU32 buttonColor     = big::g.window.button_color;
		const ImVec4 buttonColorVec = ImGui::ColorConvertU32ToFloat4(buttonColor);
		const ImU32 textColor     = big::g.window.text_color;
		const ImVec4 textColorVec = ImGui::ColorConvertU32ToFloat4(textColor);

		const ImU32 colActiveBg = buttonColor;
		const ImU32 colHoverBg =
		    ImGui::ColorConvertFloat4ToU32(ImVec4(buttonColorVec.x, buttonColorVec.y, buttonColorVec.z, 0.12f));
		const ImU32 colNormalBg   = IM_COL32(0, 0, 0, 0);
		const ImU32 colAccent     = textColor;
		const ImU32 colActiveText = textColor;
		const ImU32 colNormalText =	textColor;
		const ImU32 colIconNormal = textColor;
		const ImU32 colIconActive = textColor;

		const float rounding = 6.0f * scale;

		ImU32 bg = active ? colActiveBg : (hovered ? colHoverBg : colNormalBg);
		if (bg != colNormalBg)
		{
			dl->AddRectFilled(bb.Min, bb.Max, bg, rounding);
		}

		if (active)
		{
			const float barW = 4.0f * scale;
			dl->AddRectFilled(bb.Min, ImVec2(bb.Min.x + barW, bb.Max.y), colAccent, rounding, ImDrawFlags_RoundCornersLeft);
		}

		const float padLeft     = 20.0f * scale;
		const float iconColumnW = 20.0f * scale;
		const float iconGap     = 14.0f * scale;

		if (icon && icon[0] != '\0')
		{
			ImVec2 iconSize = ImGui::CalcTextSize(icon);
			ImVec2 iconPos  = ImVec2(bb.Min.x + padLeft, bb.Min.y + (rowHeight - iconSize.y) * 0.5f);
			dl->AddText(iconPos, active ? colIconActive : colIconNormal, icon);
		}

		ImVec2 textSize = ImGui::CalcTextSize(text.data());
		ImVec2 textPos = ImVec2(bb.Min.x + padLeft + iconColumnW + iconGap, bb.Min.y + (rowHeight - textSize.y) * 0.5f);
		dl->AddText(textPos, active ? colActiveText : colNormalText, text.data());

		return pressed;
	}
}