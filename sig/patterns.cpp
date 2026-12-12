#include "sig/patterns.h"

namespace rt::patterns
{
// null terminated pattern lists, first match wins, empty = rva map only

// twinui: start is back toast
static const char* kShowNotification_p[] = {
    nullptr,
};
static const char* kOpenSystemKBKey_p[] = {
    nullptr,
};
static const char* kLoadRegistryResourceString_p[] = {
    nullptr,
};
static const char* kLogToastActionResult_p[] = {
    nullptr,
};

// round user tiles (twinui/usercpl/authui, same source in all 3)
static const char* kCreateWicImageTile_p[] = {
    nullptr,
};
static const char* kConvertWicBitmap_p[] = {
    nullptr,
};
static const char* kUserTileFlyout_SetUserTileImage_p[] = {
    nullptr,
};
static const char* kLogonTileConfigure_p[] = {
    nullptr,
};

const rt::sig::Target kShowNotification = {
    "CImmersiveUpdateNotificationDialog::ShowNotification", L"twinui.dll",
    kShowNotification_p, 0, false};
const rt::sig::Target kOpenSystemKBKey = {
    "CImmersiveUpdateNotificationDialog::_s_OpenSystemKBKey", L"twinui.dll",
    kOpenSystemKBKey_p, 0, false};
const rt::sig::Target kLoadRegistryResourceString = {
    "CImmersiveUpdateNotificationDialog::_s_LoadRegistryResourceString", L"twinui.dll",
    kLoadRegistryResourceString_p, 0, false};
const rt::sig::Target kLogToastActionResult = {
    "CImmersiveUpdateNotificationDialog::_s_LogToastActionResult", L"twinui.dll",
    kLogToastActionResult_p, 0, false};

const rt::sig::Target kCreateWicImageTile_twinui = {
    "CreateWicImageTile", L"twinui.dll", kCreateWicImageTile_p, 0, false};
const rt::sig::Target kConvertWicBitmap_twinui = {
    "ConvertWICBitmapToHBITMAP", L"twinui.dll", kConvertWicBitmap_p, 0, false};
const rt::sig::Target kUserTileFlyout_SetUserTileImage = {
    "UserTileFlyout::_SetUserTileImage", L"twinui.dll",
    kUserTileFlyout_SetUserTileImage_p, 0, false};

const rt::sig::Target kCreateWicImageTile_usercpl = {
    "CreateWicImageTile", L"usercpl.dll", kCreateWicImageTile_p, 0, false};
const rt::sig::Target kConvertWicBitmap_usercpl = {
    "ConvertWICBitmapToHBITMAP", L"usercpl.dll", kConvertWicBitmap_p, 0, false};

const rt::sig::Target kCreateWicImageTile_authui = {
    "CreateWicImageTile", L"authui.dll", kCreateWicImageTile_p, 0, false};
const rt::sig::Target kConvertWicBitmap_authui = {
    "ConvertWICBitmapToHBITMAP", L"authui.dll", kConvertWicBitmap_p, 0, false};
const rt::sig::Target kLogonTileConfigure = {
    "CLogonUsertileElement::Configure", L"authui.dll", kLogonTileConfigure_p, 0, false};

// start menu + search: rva map only
static const char* kNone[] = {nullptr};
#define RT_MAP_TARGET(var, name, mod) \
    const rt::sig::Target var = {name, mod, kNone, 0, false}

RT_MAP_TARGET(kImmersiveColor_GetColor, "CImmersiveColor::GetColor", L"twinui.dll");
RT_MAP_TARGET(kPearl_LoadColorizedImage,
              "CPearlResourceManager::_s_LoadOptionallyColorizedImage", L"twinui.dll");
RT_MAP_TARGET(kPearl_RepaintInternal,
              "CAnimatedPearlContentVisual::_RepaintInternal", L"twinui.dll");
RT_MAP_TARGET(kPearl_UpdateLayerVisibility,
              "CPearlResourceManager::_UpdateLayerVisibility", L"twinui.dll");
RT_MAP_TARGET(kImmersiveLauncher_ShowStartView,
              "CImmersiveLauncher::ShowStartView", L"twinui.dll");
RT_MAP_TARGET(kHostElement_Create, "CHostElement::Create", L"twinui.dll");

RT_MAP_TARGET(kPearl_Initialize, "CPearl::Initialize", L"explorer.exe");
RT_MAP_TARGET(kPearl_BuildStartMenu, "CPearl::BuildStartMenu", L"explorer.exe");
RT_MAP_TARGET(kPearl_DisplayStartMenu, "CPearl::DisplayStartMenu", L"explorer.exe");
RT_MAP_TARGET(kPearl_ShowStartPage, "CPearl::ShowStartPage", L"explorer.exe");
RT_MAP_TARGET(kPearl_CloseStartMenu, "CPearl::CloseStartMenu", L"explorer.exe");
RT_MAP_TARGET(kPearl_DestroyStartMenu, "CPearl::DestroyStartMenu", L"explorer.exe");
RT_MAP_TARGET(kPearl_UpdateTheme, "CPearl::UpdateTheme", L"explorer.exe");
RT_MAP_TARGET(kTray_v_WndProc, "CTray::v_WndProc", L"explorer.exe");
RT_MAP_TARGET(kDesktopV2_Create, "DesktopV2_Create", L"explorer.exe");
RT_MAP_TARGET(kDesktopV2_Build, "DesktopV2_Build", L"explorer.exe");
RT_MAP_TARGET(kDesktopHost_Create, "CDesktopHost::_Create", L"explorer.exe");
RT_MAP_TARGET(kDesktopHost_InitializeSearchPane,
              "CDesktopHost::_InitializeSearchPane", L"explorer.exe");
RT_MAP_TARGET(kDesktopHost_AcquireSearchServices,
              "CDesktopHost::_AcquireSearchServices", L"explorer.exe");
RT_MAP_TARGET(kDesktopHost_AddWin32Controls,
              "CDesktopHost::_AddWin32Controls", L"explorer.exe");
RT_MAP_TARGET(kPearl_IsStartMenuOpen, "CPearl::IsStartMenuOpen", L"explorer.exe");
RT_MAP_TARGET(kPearl_OnStartMenuShownOnPearl,
              "CPearl::OnStartMenuShownOnPearl", L"explorer.exe");
RT_MAP_TARGET(kGridPane_CreatePane, "CStartMenuGridPane::CreatePane", L"explorer.exe");
RT_MAP_TARGET(kPearl_UpdateState, "CPearl::_UpdateState", L"explorer.exe");
RT_MAP_TARGET(kPearl_IsBottomCornerPosition, "CPearl::_IsBottomCornerPosition", L"explorer.exe");
RT_MAP_TARGET(kSwitchModeView_UpdatePearlInfo, "CSwitchModeView::UpdatePearlInfo", L"twinui.dll");
RT_MAP_TARGET(kSwitchList_PositionWindow, "CSwitchList::_PositionWindow", L"twinui.dll");
RT_MAP_TARGET(kSwitchList_IsTaskbarVisible, "CSwitchList::IsTaskbarVisible", L"twinui.dll");
RT_MAP_TARGET(kSwitchListItem_SetDesktopPearl, "CLauncherSwitchListItem::SetDesktopPearlProperties",
              L"twinui.dll");
RT_MAP_TARGET(kPearl_IsMenuMessage, "CPearl::IsMenuMessage", L"explorer.exe");
RT_MAP_TARGET(kFeatures_IsFeatureEnabled, "Features::IsFeatureEnabled", L"explorer.exe");
RT_MAP_TARGET(kDesktopHost_SetFocusToStartButton, "CDesktopHost::_SetFocusToStartButton", L"explorer.exe");
RT_MAP_TARGET(kTile_SubscribeToTiles, "CLiveTileDataProvider::SubscribeToTiles", L"twinui.dll");
RT_MAP_TARGET(kSystemTile_Initialize, "CImmersiveSystemTile::_Initialize", L"twinui.dll");
RT_MAP_TARGET(kSystemTileElement_AdjustName, "CSystemTileElement::AdjustNameBaselineLinespacing",
              L"twinui.dll");
RT_MAP_TARGET(kLauncherSettings_GetScaleFactor, "CLauncherSettings::GetScaleFactorForPart",
              L"twinui.dll");
RT_MAP_TARGET(kLauncherSettings_Global, "g_launcherSettings", L"twinui.dll");
RT_MAP_TARGET(kUserTile_OnPropertyChanged, "UserTile::OnPropertyChanged", L"twinui.dll");
RT_MAP_TARGET(kUserTile_ChangeCallback, "UserTile::s_UserTileChangeCallback", L"twinui.dll");
RT_MAP_TARGET(kView_TickleTile, "CTileView::TickleTile", L"twinui.dll");
RT_MAP_TARGET(kTickle_IsAnimatableTile, "CTickle::_IsAnimatableTile", L"twinui.dll");
RT_MAP_TARGET(kProv_SetResourceSelectors, "CLiveTileDataProvider::SetResourceSelectors",
              L"twinui.dll");
// rt touch on tiles: no edit mode / app bar when the menu is on
RT_MAP_TARGET(kPressHold_SendChangeEditMode, "CPressAndHoldGestureProvider::_SendChangeEditModeEvent",
              L"twinui.dll");
RT_MAP_TARGET(kTileSel_GestureDetected, "CTileSelectionBehavior::GestureDetected", L"twinui.dll");
RT_MAP_TARGET(kTileSel_OnKeyboardEvent, "CTileSelectionBehavior::_OnKeyboardEvent", L"twinui.dll");
RT_MAP_TARGET(kTileSel_ChangeSelection, "CTileSelectionBehavior::_ChangeSelection", L"twinui.dll");
RT_MAP_TARGET(kTileSel_FireContextMenuEvent, "CTileSelectionBehavior::_FireContextMenuEvent", L"twinui.dll");
RT_MAP_TARGET(kTileView_ChangeSelectionState, "CTileView::_ChangeSelectionState", L"twinui.dll");
RT_MAP_TARGET(kTileView_ShowCommandBar, "CTileView::_ShowCommandBarForSelectedItems", L"twinui.dll");
RT_MAP_TARGET(kTileView_OnInvokeCommandBar, "CTileView::_OnInvokeCommandBar", L"twinui.dll");
RT_MAP_TARGET(kTileView_InvokeContextMenuAsync, "CTileView::InvokeContextMenuAsync", L"twinui.dll");
RT_MAP_TARGET(kChangeEditModeEventType, "ChangeEditModeEventType", L"twinui.dll");  // data

static const NamedTarget g_all[] = {
    {&kShowNotification, "notify"},
    {&kOpenSystemKBKey, "notify"},
    {&kLoadRegistryResourceString, "notify"},
    {&kLogToastActionResult, "notify"},
    {&kCreateWicImageTile_twinui, "usertile"},
    {&kConvertWicBitmap_twinui, "usertile"},
    {&kUserTileFlyout_SetUserTileImage, "usertile"},
    {&kCreateWicImageTile_usercpl, "usertile"},
    {&kConvertWicBitmap_usercpl, "usertile"},
    {&kCreateWicImageTile_authui, "usertile"},
    {&kConvertWicBitmap_authui, "usertile"},
    {&kLogonTileConfigure, "usertile"},
    {&kImmersiveColor_GetColor, "startmenu"},
    {&kPearl_LoadColorizedImage, "startmenu"},
    {&kPearl_RepaintInternal, "startmenu"},
    {&kPearl_UpdateLayerVisibility, "startmenu"},
    {&kSwitchModeView_UpdatePearlInfo, "startmenu"},
    {&kSwitchList_PositionWindow, "startmenu"},
    {&kSwitchList_IsTaskbarVisible, "startmenu"},
    {&kSwitchListItem_SetDesktopPearl, "startmenu"},
    {&kImmersiveLauncher_ShowStartView, "startmenu"},
    {&kHostElement_Create, "startmenu"},
    {&kPearl_Initialize, "startmenu"},
    {&kPearl_BuildStartMenu, "startmenu"},
    {&kPearl_DisplayStartMenu, "startmenu"},
    {&kPearl_ShowStartPage, "startmenu"},
    {&kPearl_CloseStartMenu, "startmenu"},
    {&kPearl_DestroyStartMenu, "startmenu"},
    {&kPearl_UpdateTheme, "startmenu"},
    {&kTray_v_WndProc, "startmenu"},
    {&kDesktopV2_Create, "startmenu"},
    {&kDesktopV2_Build, "startmenu"},
    {&kPearl_IsStartMenuOpen, "startmenu"},
    {&kPearl_OnStartMenuShownOnPearl, "startmenu"},
    {&kView_TickleTile, "startmenu"},
    {&kTickle_IsAnimatableTile, "startmenu"},
    {&kProv_SetResourceSelectors, "startmenu"},
    {&kPearl_IsMenuMessage, "startmenu"},
    {&kFeatures_IsFeatureEnabled, "startmenu"},
    {&kDesktopHost_SetFocusToStartButton, "startmenu"},
    {&kPressHold_SendChangeEditMode, "tileinput"},
    {&kTileSel_GestureDetected, "tileinput"},
    {&kTileSel_OnKeyboardEvent, "tileinput"},
    {&kTileSel_ChangeSelection, "tileinput"},
    {&kTileSel_FireContextMenuEvent, "tileinput"},
    {&kTileView_ChangeSelectionState, "tileinput"},
    {&kTileView_ShowCommandBar, "tileinput"},
    {&kTileView_OnInvokeCommandBar, "tileinput"},
    {&kTileView_InvokeContextMenuAsync, "tileinput"},
    {&kDesktopHost_Create, "search"},
    {&kDesktopHost_InitializeSearchPane, "search"},
    {&kDesktopHost_AcquireSearchServices, "search"},
    {&kDesktopHost_AddWin32Controls, "search"},
};

const NamedTarget* All(int* count)
{
    if (count)
        *count = (int)(sizeof(g_all) / sizeof(g_all[0]));
    return g_all;
}
}
