/* A Windows program with a tray icon, to try the tray with: a left click says so in its window, a right click opens a
 * menu with "Quit". x86_64-w64-mingw32-gcc -municode -mwindows traytest.c -o traytest.exe -lshell32 */
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>

static WCHAR text[200] = L"no click yet";
static int clicks;

static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    NOTIFYICONDATAW data = { sizeof(data), hwnd, 1 };

    switch (msg)
    {
    case WM_APP:
        if (lp == WM_LBUTTONUP) swprintf(text, 200, L"left click %d", ++clicks);
        if (lp == WM_RBUTTONUP)
        {
            HMENU menu = CreatePopupMenu();
            POINT at;
            AppendMenuW(menu, MF_STRING, 1, L"Hello from the tray");
            AppendMenuW(menu, MF_STRING, 2, L"Quit");
            GetCursorPos(&at);
            SetForegroundWindow(hwnd);
            if (TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, at.x, at.y, 0, hwnd, NULL) == 2) DestroyWindow(hwnd);
            else wcscpy(text, L"menu closed");
            DestroyMenu(menu);
        }
        InvalidateRect(hwnd, NULL, TRUE);
        return 0;
    case WM_PAINT:
    {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(hwnd, &paint);
        TextOutW(dc, 20, 20, text, wcslen(text));
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_DESTROY:
        Shell_NotifyIconW(NIM_DELETE, &data);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, WCHAR *command, int show)
{
    WNDCLASSW cls = { 0 };
    NOTIFYICONDATAW data = { sizeof(data) };
    MSG msg;
    HWND hwnd;

    cls.lpfnWndProc = proc;
    cls.hInstance = instance;
    cls.lpszClassName = L"traytest";
    cls.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    cls.hCursor = LoadCursorW(NULL, (const WCHAR *)IDC_ARROW);
    RegisterClassW(&cls);
    hwnd = CreateWindowW(L"traytest", L"Tray test", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 320, 140, 0, 0, instance, 0);

    data.hWnd = hwnd;
    data.uID = 1;
    data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    data.uCallbackMessage = WM_APP;
    data.hIcon = LoadIconW(NULL, (const WCHAR *)IDI_INFORMATION);
    wcscpy(data.szTip, L"Tray test");
    Shell_NotifyIconW(NIM_ADD, &data);

    while (GetMessageW(&msg, 0, 0, 0))
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
