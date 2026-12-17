#include "ui/theme.hpp"

#include "imgui.h"

#include <cmath>
#include <cstdio>
#include <filesystem>

namespace cratesift::ui {

void applyFonts(float scale) {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    ImFontConfig cfg;
    cfg.SizePixels = 15.0f;
    // Prefer a clean system UI font with Latin glyphs; fall back to ImGui's embedded font.
    static const char* kWindowsFonts[] = {"C:/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/arial.ttf"};
    bool loaded = false;
#ifdef _WIN32
    for (const char* path : kWindowsFonts) {
        std::error_code ec;
        if (std::filesystem::exists(path, ec)) {
            if (io.Fonts->AddFontFromFileTTF(path, 15.0f, &cfg) != nullptr) {
                loaded = true;
                break;
            }
        }
    }
#endif
    if (!loaded) {
        if (io.Fonts->AddFontDefaultVector(&cfg) == nullptr) io.Fonts->AddFontDefault();
    }
    ImGui::GetStyle().FontScaleMain = scale;
    ImGui::GetStyle().FontSizeBase = 15.0f;
}

void applyTheme(float scale) {
    ImGuiStyle& style = ImGui::GetStyle();
    ImGui::StyleColorsDark();

    style.WindowPadding = ImVec2(10, 8);
    style.FramePadding = ImVec2(8, 5);
    style.CellPadding = ImVec2(6, 4);
    style.ItemSpacing = ImVec2(8, 6);
    style.ItemInnerSpacing = ImVec2(6, 4);
    style.ScrollbarSize = 13.0f;
    style.GrabMinSize = 10.0f;
    style.WindowRounding = 6.0f;
    style.ChildRounding = 6.0f;
    style.FrameRounding = 4.0f;
    style.PopupRounding = 5.0f;
    style.ScrollbarRounding = 6.0f;
    style.GrabRounding = 4.0f;
    style.TabRounding = 4.0f;
    style.WindowBorderSize = 1.0f;
    style.ChildBorderSize = 1.0f;
    style.FrameBorderSize = 0.0f;
    style.DisabledAlpha = 0.45f;

    ImVec4* c = style.Colors;
    c[ImGuiCol_Text] = ImVec4(0.91f, 0.93f, 0.96f, 1.00f);
    c[ImGuiCol_TextDisabled] = ImVec4(0.48f, 0.52f, 0.60f, 1.00f);
    c[ImGuiCol_WindowBg] = ImVec4(0.075f, 0.085f, 0.105f, 1.00f);
    c[ImGuiCol_ChildBg] = ImVec4(0.095f, 0.108f, 0.132f, 1.00f);
    c[ImGuiCol_PopupBg] = ImVec4(0.11f, 0.125f, 0.155f, 0.98f);
    c[ImGuiCol_Border] = ImVec4(0.20f, 0.23f, 0.29f, 0.85f);
    c[ImGuiCol_BorderShadow] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_FrameBg] = ImVec4(0.145f, 0.165f, 0.205f, 1.00f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.19f, 0.22f, 0.28f, 1.00f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.22f, 0.26f, 0.33f, 1.00f);
    c[ImGuiCol_TitleBg] = ImVec4(0.08f, 0.09f, 0.12f, 1.00f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.10f, 0.12f, 0.16f, 1.00f);
    c[ImGuiCol_MenuBarBg] = ImVec4(0.085f, 0.098f, 0.12f, 1.00f);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0.07f, 0.08f, 0.10f, 0.60f);
    c[ImGuiCol_ScrollbarGrab] = ImVec4(0.25f, 0.29f, 0.36f, 0.90f);
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.32f, 0.37f, 0.46f, 0.95f);
    c[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.38f, 0.44f, 0.55f, 1.00f);
    c[ImGuiCol_CheckMark] = ImVec4(0.25f, 0.78f, 0.72f, 1.00f);
    c[ImGuiCol_SliderGrab] = ImVec4(0.25f, 0.72f, 0.68f, 1.00f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(0.32f, 0.84f, 0.78f, 1.00f);
    c[ImGuiCol_Button] = ImVec4(0.17f, 0.20f, 0.26f, 1.00f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.24f, 0.29f, 0.38f, 1.00f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.20f, 0.60f, 0.57f, 1.00f);
    c[ImGuiCol_Header] = ImVec4(0.16f, 0.35f, 0.38f, 0.85f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.20f, 0.42f, 0.45f, 0.90f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.22f, 0.54f, 0.54f, 1.00f);
    c[ImGuiCol_Separator] = ImVec4(0.20f, 0.23f, 0.29f, 0.80f);
    c[ImGuiCol_SeparatorHovered] = ImVec4(0.25f, 0.72f, 0.68f, 0.80f);
    c[ImGuiCol_SeparatorActive] = ImVec4(0.25f, 0.78f, 0.72f, 1.00f);
    c[ImGuiCol_ResizeGrip] = ImVec4(0.25f, 0.72f, 0.68f, 0.25f);
    c[ImGuiCol_ResizeGripHovered] = ImVec4(0.25f, 0.72f, 0.68f, 0.60f);
    c[ImGuiCol_ResizeGripActive] = ImVec4(0.25f, 0.78f, 0.72f, 0.90f);
    c[ImGuiCol_PlotLines] = ImVec4(0.25f, 0.80f, 0.74f, 1.00f);
    c[ImGuiCol_PlotLinesHovered] = ImVec4(1.00f, 0.70f, 0.35f, 1.00f);
    c[ImGuiCol_PlotHistogram] = ImVec4(0.25f, 0.72f, 0.68f, 1.00f);
    c[ImGuiCol_PlotHistogramHovered] = ImVec4(0.35f, 0.86f, 0.80f, 1.00f);
    c[ImGuiCol_TableHeaderBg] = ImVec4(0.12f, 0.14f, 0.18f, 1.00f);
    c[ImGuiCol_TableBorderStrong] = ImVec4(0.22f, 0.26f, 0.32f, 0.90f);
    c[ImGuiCol_TableBorderLight] = ImVec4(0.16f, 0.19f, 0.24f, 0.80f);
    c[ImGuiCol_TextSelectedBg] = ImVec4(0.25f, 0.62f, 0.60f, 0.45f);
    c[ImGuiCol_NavCursor] = ImVec4(0.25f, 0.78f, 0.72f, 0.90f);

    style.ScaleAllSizes(scale);
    style.FontSizeBase = 15.0f;
    style.FontScaleMain = scale;
}

} // namespace cratesift::ui
