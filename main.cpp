#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#define WINVER 0x0A00
#include <windows.h>
#include <commctrl.h>
#include <algorithm>
#include <cwchar>
#include <cwctype>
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

struct CountryChoice {
    std::wstring label;
    const CountryZoneEntry* entry = nullptr;
    DYNAMIC_TIME_ZONE_INFORMATION zone{};
    bool available = false;
};

struct AppState {
    HWND zoneSelector = nullptr;
    HWND zoneSearch = nullptr;
    int selectedZone = -1;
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
                if (static_cast<int>(index) == state.selectedZone) selectedItem = item;
            } else {
                HTREEITEM countryItem = insert(continentItem, country.first, 0);
                if (!countryItem) continue;
                for (const auto index : matches) {
                    const auto& choice = state.zones[index];
                    HTREEITEM item = insert(countryItem,
                        std::wstring(choice.entry->location) + (choice.available ? L"" : L" (unavailable)"),
                        static_cast<LPARAM>(index + 1));
                    if (static_cast<int>(index) == state.selectedZone) selectedItem = item;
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

void PaintClocks(HDC dc, const AppState& state)
{
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    DrawLabel(dc, state.textFont, L"Local time", {24, 32, 274, 60}, DT_CENTER);
    DrawLabel(dc, state.textFont, L"Search countries / locations:", {326, 16, 576, 42}, DT_LEFT);

    // Calculate one shared instant from the startup sample and elapsed time.
    SYSTEMTIME utc{};
    if (!state.CurrentUtc(utc)) {
        DrawLabel(dc, state.textFont, L"Time unavailable", {24, 190, 576, 245}, DT_CENTER);
        return;
    }
    const std::wstring localTitle = state.localZoneKnown &&
        (state.localZone.StandardName[0] || state.localZone.TimeZoneKeyName[0])
        ? ZoneName(state.localZone) : L"Local time";
    DrawLabel(dc, state.textFont, localTitle.c_str(), {24, 125, 274, 185}, DT_CENTER | DT_WORDBREAK);
    SYSTEMTIME local{};
    if (SystemTimeToTzSpecificLocalTimeEx(state.localZoneKnown ? &state.localZone : nullptr, &utc, &local)) {
        DrawClock(dc, state, local, 24);
    } else {
        DrawLabel(dc, state.textFont, L"Time unavailable", {24, 190, 274, 245}, DT_CENTER);
    }

    if (state.selectedZone >= 0 && static_cast<size_t>(state.selectedZone) < state.zones.size()) {
        const auto& choice = state.zones[static_cast<size_t>(state.selectedZone)];
        const std::wstring& title = choice.label;
        DrawLabel(dc, state.textFont, title.c_str(), {326, 236, 576, 290}, DT_CENTER | DT_WORDBREAK);
        SYSTEMTIME selectedTime{};
        if (choice.available && SystemTimeToTzSpecificLocalTimeEx(&choice.zone, &utc, &selectedTime)) {
            DrawClock(dc, state, selectedTime, 326, 290);
        } else {
            DrawLabel(dc, state.textFont, L"Time unavailable", {326, 300, 576, 345}, DT_CENTER);
        }
    } else {
        DrawLabel(dc, state.textFont,
            state.zones.empty() ? L"Time zones unavailable" : L"Choose a country above to show its clock.",
            {326, 266, 576, 345}, DT_CENTER | DT_WORDBREAK);
    }

    RECT divider{299, 16, 301, 380};
    FillRect(dc, &divider, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    DrawLabel(dc, state.textFont,
        state.zoneListComplete ? L"24-hour format | Offline" : L"Some Windows time zones could not be loaded.",
        {24, 325, 274, 380}, DT_CENTER | DT_WORDBREAK);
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

        const auto instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(window, GWLP_HINSTANCE));
        state->zoneSearch = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            326, 46, 250, 28, window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(zoneSearchId)), instance, nullptr);
        if (!state->zoneSearch) return -1;
        SendMessageW(state->zoneSearch, EM_SETLIMITTEXT, 128, 0);
        SendMessageW(state->zoneSearch, EM_SETCUEBANNER, TRUE,
            reinterpret_cast<LPARAM>(L"Type the beginning of a name"));
        state->zoneSelector = CreateWindowExW(WS_EX_CLIENTEDGE, WC_TREEVIEWW, L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | TVS_HASBUTTONS | TVS_HASLINES |
            TVS_LINESATROOT | TVS_SHOWSELALWAYS,
            326, 82, 250, 146, window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(zoneSelectorId)), instance, nullptr);
        if (!state->zoneSelector) return -1;
        TreeView_SetBkColor(state->zoneSelector, RGB(0, 0, 0));
        TreeView_SetTextColor(state->zoneSelector, RGB(255, 255, 255));
        TreeView_SetLineColor(state->zoneSelector, RGB(180, 180, 180));
        SendMessageW(state->zoneSelector, TVM_SETEXTENDEDSTYLE, TVS_EX_DOUBLEBUFFER, TVS_EX_DOUBLEBUFFER);
        for (HWND control : {state->zoneSearch, state->zoneSelector}) {
            SendMessageW(control, WM_SETFONT,
                reinterpret_cast<WPARAM>(state->textFont ? state->textFont : GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        }
        if (!RebuildCountryTree(*state)) return -1;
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
        if (state && state->zoneSelector && LOWORD(wParam) == zoneSearchId && HIWORD(wParam) == EN_CHANGE) {
            if (!RebuildCountryTree(*state)) {
                MessageBoxW(window, L"Could not update the country list.", L"Error", MB_ICONERROR);
            }
            return 0;
        }
        break;
    case WM_NOTIFY: {
        if (!state || state->rebuildingTree) break;
        const auto* notification = reinterpret_cast<NMHDR*>(lParam);
        if (notification->idFrom != zoneSelectorId) break;
        if (notification->code == TVN_SELCHANGEDW) {
            const auto* change = reinterpret_cast<NMTREEVIEWW*>(lParam);
            if (change->itemNew.lParam > 0 &&
                static_cast<size_t>(change->itemNew.lParam) <= state->zones.size()) {
                state->selectedZone = static_cast<int>(change->itemNew.lParam - 1);
                InvalidateRect(window, nullptr, FALSE);
            }
            return 0;
        }
        if (notification->code == NM_CLICK) {
            TVHITTESTINFO hit{};
            GetCursorPos(&hit.pt);
            ScreenToClient(state->zoneSelector, &hit.pt);
            HTREEITEM item = TreeView_HitTest(state->zoneSelector, &hit);
            // Plus/minus buttons already toggle themselves; labels toggle on one click.
            if (item && (hit.flags & TVHT_ONITEMLABEL) && TreeView_GetChild(state->zoneSelector, item)) {
                TreeView_Expand(state->zoneSelector, item, TVE_TOGGLE);
            }
            return 0;
        }
        break;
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
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }

    if (IsWindow(window)) DestroyWindow(window);
    return result == -1 ? 1 : static_cast<int>(message.wParam);
}
