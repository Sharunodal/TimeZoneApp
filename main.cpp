#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#define WINVER 0x0A00
#include <windows.h>
#include <commctrl.h>
#include <algorithm>
#include <array>
#include <cwchar>
#include <map>
#include <string>
#include <vector>
#include "country_zones.h"

namespace {
constexpr wchar_t windowClassName[] = L"TimeZoneAppClass";
constexpr int clientWidth = 600;
constexpr int clientHeight = 400;
constexpr UINT_PTR clockTimer = 1;
constexpr int zoneSelectorId = 100;
constexpr int zoneSearchId = 101;
constexpr int chooseButtonId = 200;
constexpr int localButtonId = 210;
constexpr UINT selectZoneMessage = WM_APP + 1;
constexpr wchar_t dropdownClassName[] = L"CountryDropdownClass";

struct CountryChoice {
    std::wstring label;
    const CountryZoneEntry* entry = nullptr;
    DYNAMIC_TIME_ZONE_INFORMATION zone{};
    bool available = false;
};

struct AppState {
    HWND zoneSelector = nullptr;
    HWND zoneSearch = nullptr;
    HWND window = nullptr;
    HWND dropdown = nullptr;
    std::array<HWND, 2> chooseButtons{};
    std::array<int, 2> selectedZones{{-1, -1}}; // -1 means system local time.
    int openPanel = -1;
    bool rebuildingTree = false;
    HFONT textFont = nullptr;
    HFONT clockFont = nullptr;
    std::vector<CountryChoice> zones;
    bool zoneListComplete = true;
    ULONGLONG baseUtc100ns = 0;
    ULONGLONG baseTickMs = 0;
    DYNAMIC_TIME_ZONE_INFORMATION localZone{};
    bool localZoneKnown = false;

    void RefreshLocalZone()
    {
        localZoneKnown = GetDynamicTimeZoneInformation(&localZone) != TIME_ZONE_ID_INVALID;
    }

    void SyncClock()
    {
        // Sample wall-clock time only at startup or after a system time change.
        FILETIME time{};
        baseTickMs = GetTickCount64();
        GetSystemTimePreciseAsFileTime(&time);
        baseUtc100ns = (static_cast<ULONGLONG>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
        RefreshLocalZone();
    }

    bool CurrentUtc(SYSTEMTIME& utc) const
    {
        // Elapsed uptime includes sleep; delayed repaint messages cannot lose seconds.
        const ULONGLONG elapsedMs = GetTickCount64() - baseTickMs;
        const ULONGLONG current100ns = baseUtc100ns + elapsedMs * 10000ULL;
        FILETIME time{};
        time.dwLowDateTime = static_cast<DWORD>(current100ns);
        time.dwHighDateTime = static_cast<DWORD>(current100ns >> 32);
        return FileTimeToSystemTime(&time, &utc) != FALSE;
    }

    ~AppState()
    {
        if (textFont) DeleteObject(textFont);
        if (clockFont) DeleteObject(clockFont);
    }
};

std::wstring ZoneName(const DYNAMIC_TIME_ZONE_INFORMATION& zone)
{
    if (zone.StandardName[0]) return zone.StandardName;
    if (zone.TimeZoneKeyName[0]) return zone.TimeZoneKeyName;
    return L"Unnamed time zone";
}

void DrawLabel(HDC dc, HFONT font, const wchar_t* text, RECT bounds, UINT flags)
{
    HGDIOBJ previousFont = SelectObject(dc, font ? font : GetStockObject(DEFAULT_GUI_FONT));
    DrawTextW(dc, text, -1, &bounds, flags | DT_NOPREFIX);
    SelectObject(dc, previousFont);
}

void DrawClock(HDC dc, const AppState& state, const SYSTEMTIME& time, int left, int top = 190)
{
    wchar_t text[32]{};
    swprintf_s(text, L"%02u:%02u:%02u", static_cast<unsigned>(time.wHour),
        static_cast<unsigned>(time.wMinute), static_cast<unsigned>(time.wSecond));
    DrawLabel(dc, state.clockFont, text, {left, top, left + 250, top + 55}, DT_CENTER | DT_SINGLELINE);
    swprintf_s(text, L"%04u-%02u-%02u", static_cast<unsigned>(time.wYear),
        static_cast<unsigned>(time.wMonth), static_cast<unsigned>(time.wDay));
    DrawLabel(dc, state.textFont, text, {left, top + 60, left + 250, top + 90}, DT_CENTER | DT_SINGLELINE);
}

bool StartsWith(const std::wstring& text, const std::wstring& prefix)
{
    if (prefix.empty()) return true;
    if (text.size() < prefix.size()) return false;
    return CompareStringEx(LOCALE_NAME_INVARIANT, NORM_IGNORECASE | NORM_IGNORENONSPACE,
        text.c_str(), static_cast<int>(prefix.size()), prefix.c_str(),
        static_cast<int>(prefix.size()), nullptr, nullptr, 0) == CSTR_EQUAL;
}

bool RebuildCountryTree(AppState& state)
{
    if (state.openPanel < 0 || static_cast<size_t>(state.openPanel) >= state.selectedZones.size()) return false;
    wchar_t searchText[129]{};
    GetWindowTextW(state.zoneSearch, searchText, 129);
    std::wstring query = searchText;
    const auto first = query.find_first_not_of(L" \t\r\n");
    query = first == std::wstring::npos ? L"" : query.substr(first, query.find_last_not_of(L" \t\r\n") - first + 1);

    state.rebuildingTree = true;
    SendMessageW(state.zoneSelector, WM_SETREDRAW, FALSE, 0);
    TreeView_DeleteAllItems(state.zoneSelector);
    bool success = true;
    bool anyMatches = false;
    HTREEITEM selectedItem = nullptr;
    const auto insert = [&](HTREEITEM parent, const std::wstring& text, LPARAM choice) {
        TVINSERTSTRUCTW item{};
        item.hParent = parent;
        item.hInsertAfter = TVI_LAST;
        item.item.mask = TVIF_TEXT | TVIF_PARAM;
        item.item.pszText = const_cast<wchar_t*>(text.c_str());
        item.item.lParam = choice; // Zero is a branch; positive values index the stable choices.
        HTREEITEM result = reinterpret_cast<HTREEITEM>(SendMessageW(state.zoneSelector,
            TVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&item)));
        if (!result) success = false;
        return result;
    };
    constexpr const wchar_t* continents[] = {
        L"Africa", L"Antarctica", L"Asia", L"Europe", L"North America", L"Oceania", L"South America"
    };
    for (const auto* continent : continents) {
        std::map<std::wstring, std::vector<size_t>> countries;
        for (size_t index = 0; index < state.zones.size(); ++index) {
            const auto& choice = state.zones[index];
            if (std::wcscmp(choice.entry->continent, continent) == 0) {
                countries[choice.entry->country].push_back(index);
            }
        }
        HTREEITEM continentItem = nullptr;
        for (const auto& country : countries) {
            std::vector<size_t> matches;
            for (const auto index : country.second) {
                const auto& choice = state.zones[index];
                if (StartsWith(continent, query) || StartsWith(country.first, query) ||
                    StartsWith(choice.entry->location, query) || StartsWith(choice.label, query)) {
                    matches.push_back(index);
                }
            }
            if (matches.empty()) continue;
            anyMatches = true;
            if (!continentItem) continentItem = insert(TVI_ROOT, continent, 0);
            if (!continentItem) continue;
            if (country.second.size() == 1) {
                const size_t index = matches.front();
                const auto& choice = state.zones[index];
                HTREEITEM item = insert(continentItem,
                    country.first + (choice.available ? L"" : L" (unavailable)"),
                    static_cast<LPARAM>(index + 1));
                if (static_cast<int>(index) == state.selectedZones[static_cast<size_t>(state.openPanel)]) selectedItem = item;
            } else {
                HTREEITEM countryItem = insert(continentItem, country.first, 0);
                if (!countryItem) continue;
                for (const auto index : matches) {
                    const auto& choice = state.zones[index];
                    HTREEITEM item = insert(countryItem,
                        std::wstring(choice.entry->location) + (choice.available ? L"" : L" (unavailable)"),
                        static_cast<LPARAM>(index + 1));
                    if (static_cast<int>(index) == state.selectedZones[static_cast<size_t>(state.openPanel)]) selectedItem = item;
                }
                if (!query.empty()) TreeView_Expand(state.zoneSelector, countryItem, TVE_EXPAND);
            }
        }
        if (continentItem && !query.empty()) TreeView_Expand(state.zoneSelector, continentItem, TVE_EXPAND);
    }
    if (!anyMatches) insert(TVI_ROOT, L"No matching countries or locations", 0);
    if (selectedItem && !query.empty()) TreeView_SelectItem(state.zoneSelector, selectedItem);
    SendMessageW(state.zoneSelector, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(state.zoneSelector, nullptr, TRUE);
    state.rebuildingTree = false;
    return success;
}

void CloseDropdown(AppState& state, bool restoreFocus)
{
    const int panel = state.openPanel;
    const HWND focus = GetFocus();
    const bool focusInside = focus == state.dropdown || IsChild(state.dropdown, focus);
    state.openPanel = -1;
    ShowWindow(state.dropdown, SW_HIDE);
    if (restoreFocus && panel >= 0) {
        SetFocus(state.chooseButtons[static_cast<size_t>(panel)]);
    } else if (focusInside && GetForegroundWindow() == state.window) {
        // Never leave keyboard input focused on a hidden search field.
        SetFocus(state.window);
    }
}

void ToggleDropdown(AppState& state, int panel)
{
    if (state.openPanel == panel) {
        CloseDropdown(state, true);
        return;
    }
    state.openPanel = panel;
    // Reset each newly opened list to continents; the two clock selections remain independent.
    state.rebuildingTree = true;
    SetWindowTextW(state.zoneSearch, L"");
    state.rebuildingTree = false;
    if (!RebuildCountryTree(state)) {
        CloseDropdown(state, false);
        MessageBoxW(state.window, L"Could not update the country list.", L"Error", MB_ICONERROR);
        return;
    }
    SetWindowPos(state.dropdown, HWND_TOP, panel == 0 ? 24 : 326, 98, 250, 278, SWP_SHOWWINDOW);
    SetFocus(state.zoneSearch);
}

void CommitTreeChoice(AppState& state, HTREEITEM item)
{
    if (!item || state.openPanel < 0) return;
    TVITEMW info{};
    info.mask = TVIF_PARAM;
    info.hItem = item;
    if (SendMessageW(state.zoneSelector, TVM_GETITEMW, 0, reinterpret_cast<LPARAM>(&info)) && info.lParam > 0) {
        // Finish the tree's mouse/key handling before hiding its containing dropdown.
        PostMessageW(state.window, selectZoneMessage, static_cast<WPARAM>(info.lParam - 1), state.openPanel);
    }
}

LRESULT CALLBACK DropdownProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    auto* state = reinterpret_cast<AppState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    switch (message) {
    case WM_NCCREATE: {
        const auto* creation = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(creation->lpCreateParams));
        return TRUE;
    }
    case WM_CREATE: {
        if (!state) return -1;
        const auto instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(window, GWLP_HINSTANCE));
        state->zoneSearch = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            8, 8, 232, 28, window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(zoneSearchId)), instance, nullptr);
        state->zoneSelector = CreateWindowExW(WS_EX_CLIENTEDGE, WC_TREEVIEWW, L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | TVS_HASBUTTONS | TVS_HASLINES |
            TVS_LINESATROOT | TVS_SHOWSELALWAYS,
            8, 44, 232, 222, window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(zoneSelectorId)), instance, nullptr);
        if (!state->zoneSearch || !state->zoneSelector) return -1;
        SendMessageW(state->zoneSearch, EM_SETLIMITTEXT, 128, 0);
        SendMessageW(state->zoneSearch, EM_SETCUEBANNER, TRUE,
            reinterpret_cast<LPARAM>(L"Search by name..."));
        TreeView_SetBkColor(state->zoneSelector, RGB(0, 0, 0));
        TreeView_SetTextColor(state->zoneSelector, RGB(255, 255, 255));
        TreeView_SetLineColor(state->zoneSelector, RGB(180, 180, 180));
        SendMessageW(state->zoneSelector, TVM_SETEXTENDEDSTYLE, TVS_EX_DOUBLEBUFFER, TVS_EX_DOUBLEBUFFER);
        for (HWND control : {state->zoneSearch, state->zoneSelector}) {
            SendMessageW(control, WM_SETFONT,
                reinterpret_cast<WPARAM>(state->textFont ? state->textFont : GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        }
        return 0;
    }
    case WM_COMMAND:
        if (state && !state->rebuildingTree && state->openPanel >= 0 &&
            LOWORD(wParam) == zoneSearchId && HIWORD(wParam) == EN_CHANGE) {
            if (!RebuildCountryTree(*state)) {
                MessageBoxW(state->window, L"Could not update the country list.", L"Error", MB_ICONERROR);
            }
            return 0;
        }
        break;
    case WM_NOTIFY: {
        if (!state || state->rebuildingTree || state->openPanel < 0) break;
        const auto* notification = reinterpret_cast<NMHDR*>(lParam);
        if (notification->idFrom == zoneSelectorId && notification->code == NM_CLICK) {
            TVHITTESTINFO hit{};
            GetCursorPos(&hit.pt);
            ScreenToClient(state->zoneSelector, &hit.pt);
            HTREEITEM item = TreeView_HitTest(state->zoneSelector, &hit);
            if (item && (hit.flags & TVHT_ONITEMLABEL)) {
                if (TreeView_GetChild(state->zoneSelector, item)) {
                    TreeView_Expand(state->zoneSelector, item, TVE_TOGGLE);
                } else {
                    CommitTreeChoice(*state, item);
                }
            }
            return 0;
        }
        break;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, RGB(255, 255, 255));
        SetBkColor(dc, RGB(0, 0, 0));
        return reinterpret_cast<LRESULT>(GetStockObject(BLACK_BRUSH));
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        FillRect(dc, &paint.rcPaint, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        EndPaint(window, &paint);
        return 0;
    }
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

void PaintClocks(HDC dc, const AppState& state)
{
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    SYSTEMTIME utc{};
    const bool timeKnown = state.CurrentUtc(utc);
    for (size_t panel = 0; panel < state.selectedZones.size(); ++panel) {
        const int left = panel == 0 ? 24 : 326;
        DrawLabel(dc, state.textFont, panel == 0 ? L"Clock 1" : L"Clock 2",
            {left, 28, left + 250, 54}, DT_CENTER);
        const int selection = state.selectedZones[panel];
        std::wstring title;
        SYSTEMTIME time{};
        bool available = false;
        if (selection < 0) {
            title = state.localZoneKnown && (state.localZone.StandardName[0] || state.localZone.TimeZoneKeyName[0])
                ? L"Local time\n" + ZoneName(state.localZone) : L"Local time";
            available = timeKnown && SystemTimeToTzSpecificLocalTimeEx(
                state.localZoneKnown ? &state.localZone : nullptr, &utc, &time);
        } else if (static_cast<size_t>(selection) < state.zones.size()) {
            const auto& choice = state.zones[static_cast<size_t>(selection)];
            title = choice.label;
            available = timeKnown && choice.available &&
                SystemTimeToTzSpecificLocalTimeEx(&choice.zone, &utc, &time);
        }
        DrawLabel(dc, state.textFont, title.c_str(), {left, 125, left + 250, 185}, DT_CENTER | DT_WORDBREAK);
        if (available) {
            DrawClock(dc, state, time, left);
        } else {
            DrawLabel(dc, state.textFont, L"Time unavailable", {left, 190, left + 250, 245}, DT_CENTER);
        }
    }
    RECT divider{299, 24, 301, 310};
    FillRect(dc, &divider, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    DrawLabel(dc, state.textFont,
        state.zoneListComplete ? L"24-hour format | Offline" : L"Some Windows time zones could not be loaded.",
        {24, 345, 576, 380}, DT_CENTER | DT_WORDBREAK);
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    auto* state = reinterpret_cast<AppState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    switch (message) {
    case WM_NCCREATE: {
        const auto* creation = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(creation->lpCreateParams));
        return TRUE;
    }
    case WM_CREATE: {
        if (!state) return -1;
        state->SyncClock();
        state->textFont = CreateFontW(-17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH, L"Segoe UI");
        state->clockFont = CreateFontW(-42, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH, L"Consolas");

        std::vector<DYNAMIC_TIME_ZONE_INFORMATION> installedZones;
        for (DWORD index = 0;; ++index) {
            DYNAMIC_TIME_ZONE_INFORMATION zone{};
            const DWORD result = EnumDynamicTimeZoneInformation(index, &zone);
            if (result == ERROR_NO_MORE_ITEMS) break;
            if (result != ERROR_SUCCESS) {
                state->zoneListComplete = false;
                break;
            }
            installedZones.push_back(zone);
        }
        for (const auto& entry : countryZoneEntries) {
            CountryChoice choice;
            choice.entry = &entry;
            choice.label = entry.country;
            if (entry.location[0]) {
                choice.label += L" \u2014 ";
                choice.label += entry.location;
            }
            const auto found = std::find_if(installedZones.begin(), installedZones.end(),
                [&](const auto& zone) { return std::wcscmp(zone.TimeZoneKeyName, entry.windowsId) == 0; });
            if (entry.windowsId[0] && found != installedZones.end()) {
                choice.zone = *found;
                choice.available = true;
            }
            state->zones.push_back(choice);
        }
        std::sort(state->zones.begin(), state->zones.end(), [](const auto& a, const auto& b) {
            return a.label < b.label;
        });

        state->window = window;
        const auto instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(window, GWLP_HINSTANCE));
        for (size_t panel = 0; panel < state->chooseButtons.size(); ++panel) {
            const int left = panel == 0 ? 24 : 326;
            state->chooseButtons[panel] = CreateWindowExW(0, L"BUTTON", L"Choose location \u25be",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                left, 62, 186, 30, window,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(chooseButtonId + panel)), instance, nullptr);
            HWND reset = CreateWindowExW(0, L"BUTTON", L"Local",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                left + 194, 62, 56, 30, window,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(localButtonId + panel)), instance, nullptr);
            if (!state->chooseButtons[panel] || !reset) return -1;
        }
        state->dropdown = CreateWindowExW(WS_EX_CONTROLPARENT, dropdownClassName, L"",
            WS_CHILD | WS_BORDER | WS_CLIPCHILDREN, 24, 98, 250, 278,
            window, nullptr, instance, state);
        if (!state->dropdown) return -1;
        if (!SetTimer(window, clockTimer, 250, nullptr)) return -1;
        return 0;
    }
    case WM_TIMECHANGE:
        if (state) {
            state->SyncClock();
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;
    case WM_SETTINGCHANGE:
        if (state) {
            // Refresh zone settings without sampling wall-clock time again.
            state->RefreshLocalZone();
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;
    case WM_COMMAND:
        if (state && HIWORD(wParam) == BN_CLICKED) {
            const int id = LOWORD(wParam);
            if (id >= chooseButtonId && id < chooseButtonId + 2) {
                ToggleDropdown(*state, id - chooseButtonId);
                return 0;
            }
            if (id >= localButtonId && id < localButtonId + 2) {
                CloseDropdown(*state, false);
                state->RefreshLocalZone();
                state->selectedZones[static_cast<size_t>(id - localButtonId)] = -1;
                InvalidateRect(window, nullptr, FALSE);
                return 0;
            }
        }
        break;
    case selectZoneMessage:
        if (state && lParam >= 0 && lParam < 2 && static_cast<size_t>(wParam) < state->zones.size()) {
            state->selectedZones[static_cast<size_t>(lParam)] = static_cast<int>(wParam);
            CloseDropdown(*state, true);
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;
    case WM_ACTIVATEAPP:
        if (state && !wParam && state->dropdown) CloseDropdown(*state, false);
        break;
    case WM_DRAWITEM: {
        if (!state || !lParam) break;
        const auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        if (item->CtlType != ODT_BUTTON) break;
        FillRect(item->hDC, &item->rcItem, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        FrameRect(item->hDC, &item->rcItem, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
        RECT textBounds = item->rcItem;
        if (item->itemState & ODS_SELECTED) OffsetRect(&textBounds, 1, 1);
        wchar_t label[64]{};
        GetWindowTextW(item->hwndItem, label, 64);
        SetBkMode(item->hDC, TRANSPARENT);
        SetTextColor(item->hDC, RGB(255, 255, 255));
        DrawLabel(item->hDC, state->textFont, label, textBounds, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if (item->itemState & ODS_FOCUS) {
            RECT focus = item->rcItem;
            InflateRect(&focus, -3, -3);
            DrawFocusRect(item->hDC, &focus);
        }
        return TRUE;
    }
    case WM_TIMER:
        if (wParam == clockTimer) {
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        }
        break;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, RGB(255, 255, 255));
        SetBkColor(dc, RGB(0, 0, 0));
        return reinterpret_cast<LRESULT>(GetStockObject(BLACK_BRUSH));
    }
    case WM_ERASEBKGND:
        // WM_PAINT draws the background as part of the complete frame.
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT bounds{};
        GetClientRect(window, &bounds);
        const int width = bounds.right - bounds.left;
        const int height = bounds.bottom - bounds.top;

        if (dc && width > 0 && height > 0) {
            HDC bufferDc = CreateCompatibleDC(dc);
            // Use the display DC so the bitmap has the display's color format.
            HBITMAP bufferBitmap = bufferDc ? CreateCompatibleBitmap(dc, width, height) : nullptr;
            HGDIOBJ previousBitmap = bufferBitmap ? SelectObject(bufferDc, bufferBitmap) : nullptr;
            const bool buffered = previousBitmap && previousBitmap != HGDI_ERROR;

            const auto drawFrame = [&](HDC target) {
                FillRect(target, &bounds, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
                if (state) PaintClocks(target, *state);
            };

            if (buffered) {
                // Finish drawing off-screen before presenting anything to the window.
                drawFrame(bufferDc);
                if (!BitBlt(dc, 0, 0, width, height, bufferDc, 0, 0, SRCCOPY)) {
                    drawFrame(dc);
                }
                SelectObject(bufferDc, previousBitmap);
            } else {
                // Keep the window usable if allocating the buffer fails.
                drawFrame(dc);
            }

            if (bufferBitmap) DeleteObject(bufferBitmap);
            if (bufferDc) DeleteDC(bufferDc);
        }
        EndPaint(window, &paint);
        return 0;
    }
    case WM_DESTROY:
        KillTimer(window, clockTimer);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
    // Keep the requested client dimensions in physical pixels under display scaling.
    SetProcessDPIAware();

    INITCOMMONCONTROLSEX controls{};
    controls.dwSize = sizeof(controls);
    controls.dwICC = ICC_TREEVIEW_CLASSES;
    if (!InitCommonControlsEx(&controls)) {
        MessageBoxW(nullptr, L"Could not initialize the country list control.", L"Error", MB_ICONERROR);
        return 1;
    }

    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = windowClassName;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);

    if (!RegisterClassW(&windowClass)) {
        MessageBoxW(nullptr, L"Could not register the window class.", L"Error", MB_ICONERROR);
        return 1;
    }

    WNDCLASSW dropdownClass{};
    dropdownClass.lpfnWndProc = DropdownProc;
    dropdownClass.hInstance = instance;
    dropdownClass.lpszClassName = dropdownClassName;
    dropdownClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassW(&dropdownClass)) {
        MessageBoxW(nullptr, L"Could not register the location selector.", L"Error", MB_ICONERROR);
        return 1;
    }

    // A fixed-size window with a title bar, minimize button, and close button.
    constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    RECT bounds{0, 0, clientWidth, clientHeight};
    if (!AdjustWindowRectEx(&bounds, style, FALSE, 0)) {
        return 1;
    }

    AppState state;
    HWND window = CreateWindowExW(
        0, windowClassName, L"Offline Clocks", style,
        CW_USEDEFAULT, CW_USEDEFAULT,
        bounds.right - bounds.left, bounds.bottom - bounds.top,
        nullptr, nullptr, instance, &state);

    if (!window) {
        MessageBoxW(nullptr, L"Could not create the window.", L"Error", MB_ICONERROR);
        return 1;
    }

    ShowWindow(window, showCommand);
    UpdateWindow(window);

    MSG message{};
    int result;
    while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        if (state.openPanel >= 0) {
            const bool insideDropdown = message.hwnd == state.dropdown || IsChild(state.dropdown, message.hwnd);
            const bool selectorButton = message.hwnd == state.chooseButtons[0] || message.hwnd == state.chooseButtons[1];
            if ((message.message == WM_LBUTTONDOWN || message.message == WM_RBUTTONDOWN ||
                 message.message == WM_MBUTTONDOWN || message.message == WM_NCLBUTTONDOWN) &&
                !insideDropdown && !selectorButton) {
                CloseDropdown(state, false);
            }
            if (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE) {
                CloseDropdown(state, true);
                continue;
            }
            if (insideDropdown && message.message == WM_KEYDOWN && message.wParam == VK_RETURN) {
                if (message.hwnd == state.zoneSearch) {
                    SetFocus(state.zoneSelector);
                } else {
                    HTREEITEM item = TreeView_GetSelection(state.zoneSelector);
                    if (item && TreeView_GetChild(state.zoneSelector, item)) {
                        TreeView_Expand(state.zoneSelector, item, TVE_EXPAND);
                    } else {
                        CommitTreeChoice(state, item);
                    }
                }
                continue;
            }
        }
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (state.openPanel >= 0) {
            HWND focus = GetFocus();
            if (focus != state.dropdown && !IsChild(state.dropdown, focus) &&
                focus != state.chooseButtons[static_cast<size_t>(state.openPanel)]) {
                CloseDropdown(state, false);
            }
        }
    }

    if (IsWindow(window)) DestroyWindow(window);
    return result == -1 ? 1 : static_cast<int>(message.wParam);
}
