// every function the features need, empty pattern list = rva map only
#pragma once

#include "sig/sig.h"

namespace rt::patterns
{
// twinui
extern const rt::sig::Target kShowNotification;
extern const rt::sig::Target kOpenSystemKBKey;
extern const rt::sig::Target kLoadRegistryResourceString;
extern const rt::sig::Target kLogToastActionResult;

extern const rt::sig::Target kCreateWicImageTile_twinui;
extern const rt::sig::Target kConvertWicBitmap_twinui;
extern const rt::sig::Target kUserTileFlyout_SetUserTileImage;
extern const rt::sig::Target kUserTile_OnPropertyChanged;
extern const rt::sig::Target kUserTile_ChangeCallback;

// usercpl
extern const rt::sig::Target kCreateWicImageTile_usercpl;
extern const rt::sig::Target kConvertWicBitmap_usercpl;

// authui
extern const rt::sig::Target kCreateWicImageTile_authui;
extern const rt::sig::Target kConvertWicBitmap_authui;
extern const rt::sig::Target kLogonTileConfigure;

// start menu + search, rva map only
extern const rt::sig::Target kImmersiveColor_GetColor;
extern const rt::sig::Target kPearl_LoadColorizedImage;
extern const rt::sig::Target kPearl_RepaintInternal;
extern const rt::sig::Target kPearl_UpdateLayerVisibility;
extern const rt::sig::Target kImmersiveLauncher_ShowStartView;
extern const rt::sig::Target kHostElement_Create;
// explorer
extern const rt::sig::Target kPearl_Initialize;
extern const rt::sig::Target kPearl_BuildStartMenu;
extern const rt::sig::Target kPearl_DisplayStartMenu;
extern const rt::sig::Target kPearl_ShowStartPage;
extern const rt::sig::Target kPearl_CloseStartMenu;
extern const rt::sig::Target kPearl_DestroyStartMenu;
extern const rt::sig::Target kPearl_UpdateTheme;
extern const rt::sig::Target kTray_v_WndProc;
extern const rt::sig::Target kDesktopV2_Create;
extern const rt::sig::Target kDesktopV2_Build;
extern const rt::sig::Target kDesktopHost_Create;
extern const rt::sig::Target kDesktopHost_InitializeSearchPane;
extern const rt::sig::Target kDesktopHost_AcquireSearchServices;
extern const rt::sig::Target kDesktopHost_AddWin32Controls;
extern const rt::sig::Target kPearl_IsStartMenuOpen;
extern const rt::sig::Target kPearl_OnStartMenuShownOnPearl;
// windhawk mod stuff: tiles, header scaling, pearl state
extern const rt::sig::Target kGridPane_CreatePane;
extern const rt::sig::Target kPearl_UpdateState;
extern const rt::sig::Target kPearl_IsBottomCornerPosition;
extern const rt::sig::Target kSwitchModeView_UpdatePearlInfo;
extern const rt::sig::Target kSwitchList_PositionWindow;
extern const rt::sig::Target kSwitchList_IsTaskbarVisible;
extern const rt::sig::Target kSwitchListItem_SetDesktopPearl;
// tray -> menu routing
extern const rt::sig::Target kPearl_IsMenuMessage;
extern const rt::sig::Target kFeatures_IsFeatureEnabled;
extern const rt::sig::Target kDesktopHost_SetFocusToStartButton;
extern const rt::sig::Target kTile_SubscribeToTiles;
// menu live tiles
extern const rt::sig::Target kView_TickleTile;
extern const rt::sig::Target kTickle_IsAnimatableTile;
extern const rt::sig::Target kProv_SetResourceSelectors;  // menu tile cache
extern const rt::sig::Target kSystemTile_Initialize;
extern const rt::sig::Target kSystemTileElement_AdjustName;
extern const rt::sig::Target kLauncherSettings_GetScaleFactor;
extern const rt::sig::Target kLauncherSettings_Global;  // twinui (data)
// rt touch on tiles
extern const rt::sig::Target kPressHold_SendChangeEditMode;
extern const rt::sig::Target kTileSel_GestureDetected;
extern const rt::sig::Target kTileSel_OnKeyboardEvent;
extern const rt::sig::Target kTileSel_ChangeSelection;
extern const rt::sig::Target kTileSel_FireContextMenuEvent;
extern const rt::sig::Target kTileView_ChangeSelectionState;
extern const rt::sig::Target kTileView_ShowCommandBar;
extern const rt::sig::Target kTileView_OnInvokeCommandBar;
extern const rt::sig::Target kTileView_InvokeContextMenuAsync;
extern const rt::sig::Target kChangeEditModeEventType;  // twinui (data)

// for the log, how many we resolved
struct NamedTarget
{
    const rt::sig::Target* target;
    const char* feature;
};
const NamedTarget* All(int* count);
}
