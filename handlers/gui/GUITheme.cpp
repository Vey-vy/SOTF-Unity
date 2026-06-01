#include "pch-il2cpp.h"
#include "gui/GUITheme.h"
#include <imgui/imgui.h>

void ApplyTheme()
{
    ImGuiStyle& style = ImGui::GetStyle();
    ImVec4* colors = style.Colors;

    const ImVec4 Text_Main = ImVec4(0.95f, 0.95f, 0.95f, 1.00f);
    const ImVec4 Text_Dim = ImVec4(0.60f, 0.60f, 0.60f, 1.00f);

    const ImVec4 Accent_Primary = ImVec4(0.15f, 0.50f, 0.85f, 1.00f);
    const ImVec4 Accent_Hover = ImVec4(0.25f, 0.60f, 0.95f, 1.00f);
    const ImVec4 Accent_Active = ImVec4(0.10f, 0.40f, 0.75f, 1.00f);

    colors[ImGuiCol_WindowBg] = ImVec4(0.05f, 0.05f, 0.06f, 0.75f);
    colors[ImGuiCol_ChildBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_PopupBg] = ImVec4(0.08f, 0.08f, 0.09f, 0.95f);

    colors[ImGuiCol_Text] = Text_Main;
    colors[ImGuiCol_TextDisabled] = Text_Dim;


    colors[ImGuiCol_Border] = ImVec4(0.25f, 0.25f, 0.27f, 0.60f);
    colors[ImGuiCol_BorderShadow] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);


    colors[ImGuiCol_FrameBg] = ImVec4(0.12f, 0.12f, 0.14f, 0.90f);
    colors[ImGuiCol_FrameBgHovered] = ImVec4(0.18f, 0.18f, 0.20f, 1.00f);
    colors[ImGuiCol_FrameBgActive] = ImVec4(0.22f, 0.22f, 0.25f, 1.00f);

    colors[ImGuiCol_TitleBg] = ImVec4(0.04f, 0.04f, 0.05f, 0.90f);
    colors[ImGuiCol_TitleBgActive] = ImVec4(0.06f, 0.06f, 0.07f, 1.00f);
    colors[ImGuiCol_TitleBgCollapsed] = ImVec4(0.00f, 0.00f, 0.00f, 0.50f);

    colors[ImGuiCol_Button] = ImVec4(0.15f, 0.15f, 0.17f, 1.00f);
    colors[ImGuiCol_ButtonHovered] = Accent_Hover;
    colors[ImGuiCol_ButtonActive] = Accent_Active;

    colors[ImGuiCol_Header] = ImVec4(0.15f, 0.15f, 0.17f, 0.80f);
    colors[ImGuiCol_HeaderHovered] = ImVec4(0.20f, 0.20f, 0.22f, 1.00f);
    colors[ImGuiCol_HeaderActive] = Accent_Primary;

    colors[ImGuiCol_ScrollbarBg] = ImVec4(0.02f, 0.02f, 0.02f, 0.50f);
    colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.20f, 0.20f, 0.22f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.25f, 0.25f, 0.27f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabActive] = Accent_Primary;

    colors[ImGuiCol_CheckMark] = Accent_Hover;
    colors[ImGuiCol_SliderGrab] = Accent_Hover;
    colors[ImGuiCol_SliderGrabActive] = Accent_Active;
    colors[ImGuiCol_Separator] = ImVec4(0.25f, 0.25f, 0.27f, 0.60f);
    colors[ImGuiCol_SeparatorHovered] = Accent_Hover;
    colors[ImGuiCol_SeparatorActive] = Accent_Primary;

    colors[ImGuiCol_Tab] = ImVec4(0.10f, 0.10f, 0.12f, 0.80f);
    colors[ImGuiCol_TabHovered] = Accent_Hover;
    colors[ImGuiCol_TabActive] = Accent_Primary;
    colors[ImGuiCol_TabUnfocused] = ImVec4(0.08f, 0.08f, 0.09f, 0.80f);
    colors[ImGuiCol_TabUnfocusedActive] = ImVec4(0.12f, 0.12f, 0.14f, 1.00f);

    style.WindowPadding = ImVec2(10.0f, 10.0f);
    style.FramePadding = ImVec2(6.0f, 4.0f);
    style.ItemSpacing = ImVec2(8.0f, 6.0f);
    style.ItemInnerSpacing = ImVec2(6.0f, 6.0f);
    style.ScrollbarSize = 12.0f;
    style.GrabMinSize = 10.0f;

    style.WindowRounding = 6.0f;
    style.ChildRounding = 4.0f;
    style.FrameRounding = 4.0f;
    style.PopupRounding = 4.0f;
    style.ScrollbarRounding = 12.0f;
    style.GrabRounding = 4.0f;
    style.TabRounding = 4.0f;

    style.WindowBorderSize = 1.0f;
    style.ChildBorderSize = 1.0f;
    style.PopupBorderSize = 1.0f;
    style.FrameBorderSize = 1.0f;
}