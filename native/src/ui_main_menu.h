#pragma once
#include "ui_overlay.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <array>
#include <vector>

namespace ui_main_menu {

void SetEquipment(const std::array<ui_overlay::EquipItem, 16>& equipped,
                  const std::vector<ui_overlay::EquipItem>& bag_gear);
void SetMounts(const std::vector<ui_overlay::MountEntry>& mounts);
void SetGsSetCatalog(const ui_overlay::GsSetCatalog& catalog);
void SetGsCommands(const ui_overlay::GsCommandCatalog& catalog);
void SetGsActiveMode(const std::string& mode);
void SetGsWeaponsLocked(bool locked);
bool IsGsWeaponsLocked();
void SetMenuItems(const std::vector<ui_overlay::MainMenuItem>& items);

void Toggle();
void OpenPanel(const char* panel_id);
void Close();
bool IsOpen();
bool IsTextInputActive();
void CancelTextInput();

void HandleGamepadInput(WORD pressed, WORD hold_dpad, WORD confirm_btn, WORD cancel_btn);
void Render();

} // namespace ui_main_menu
