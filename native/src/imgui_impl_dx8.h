#pragma once

struct IDirect3DDevice8;
struct ImDrawData;

bool ImGui_ImplDX8_Init(IDirect3DDevice8* device);
void ImGui_ImplDX8_Shutdown();
void ImGui_ImplDX8_NewFrame();
void ImGui_ImplDX8_RenderDrawData(ImDrawData* draw_data);
void ImGui_ImplDX8_InvalidateDeviceObjects();
bool ImGui_ImplDX8_CreateDeviceObjects();
