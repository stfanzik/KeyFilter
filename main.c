#include <windows.h>
#include <shellapi.h>
#include <mmsystem.h>
#include <wtsapi32.h>
#include <stdio.h>
#include <wchar.h>
#include "core.h"

#define WM_TRAY (WM_APP + 1)
static Filter F;
static WORD vks[NKEYS];
static int enabled = 1, menu_open = 0, other_ms = 30, wasd_ms = 30, game_filter = 0, voice_key = 0x2D;
static UINT taskbar_msg;
static wchar_t ini[MAX_PATH];
static NOTIFYICONDATAW nid;

static uint64_t now_us(void) {
    LARGE_INTEGER c, q;
    QueryPerformanceCounter(&c); QueryPerformanceFrequency(&q);
    return (uint64_t)(c.QuadPart / q.QuadPart * 1000000 + c.QuadPart % q.QuadPart * 1000000 / q.QuadPart);
}
static INPUT make(int id, int up) {
    INPUT in = {0};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vks[id];
    in.ki.wScan = id & 0xFF;
    in.ki.dwFlags = KEYEVENTF_SCANCODE | (up ? KEYEVENTF_KEYUP : 0);
    if ((id & 0x100) && vks[id] != VK_RSHIFT) in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    return in;
}

static int send_keys(const int *ups, int n, int down) {
    INPUT in[NKEYS + 1];
    int c = 0;
    for (int i = 0; i < n; i++) in[c++] = make(ups[i], 1);
    if (down >= 0) in[c++] = make(down, 0);
    if (!c) return 1;
    int sent = (int)SendInput(c, in, sizeof(INPUT));
    for (int i = sent; i < n; i++) kf_retry(&F, ups[i], now_us() + 10000);
    return sent == c;
}
static void release(int mode) {
    int ups[NKEYS];
    int n = kf_collect(&F, now_us(), mode, ups);
    send_keys(ups, n, -1);
}

static void release_on_exit(void) {
    uint64_t due;
    release(KF_HELD);
    for (int i = 0; i < 50 && kf_next(&F, &due); i++) { Sleep(10); release(KF_HELD); }
}
static LONG WINAPI on_crash(EXCEPTION_POINTERS *e) {
    (void)e; release(KF_HELD);
    return EXCEPTION_CONTINUE_SEARCH;
}
static void CALLBACK on_foreground(HWINEVENTHOOK h, DWORD ev, HWND w, LONG obj, LONG child, DWORD th, DWORD t) {
    (void)h; (void)ev; (void)w; (void)obj; (void)child; (void)th; (void)t;
    release(KF_PENDING);   /* только отложенные, а то alt+tab сломается */
}
static LRESULT CALLBACK hook(int code, WPARAM wp, LPARAM lp) {
    const KBDLLHOOKSTRUCT *k = (const KBDLLHOOKSTRUCT *)lp;
    if (code != HC_ACTION || (k->flags & LLKHF_INJECTED) ||
        !k->scanCode || k->scanCode > 0xFF || k->vkCode == VK_PAUSE)
        return CallNextHookEx(NULL, code, wp, lp);
    int id = k->scanCode | ((k->flags & LLKHF_EXTENDED) ? 0x100 : 0);
    vks[id] = (WORD)k->vkCode;
    F.mod[id] = (k->vkCode >= VK_LSHIFT && k->vkCode <= VK_RMENU) ||
                k->vkCode == VK_LWIN || k->vkCode == VK_RWIN;
    int up = wp == WM_KEYUP || wp == WM_SYSKEYUP;
    if (!enabled || menu_open) {
        kf_track(&F, id, up);
        return CallNextHookEx(NULL, code, wp, lp);
    }
    int action, ups[NKEYS], n = 0;
    if (up) action = kf_up(&F, id, now_us());
    else action = kf_down(&F, id, now_us(), ups, &n);
    if (action == KF_DROP) return 1;
    if (action == KF_REINJECT) {
        if (send_keys(ups, n, id)) return 1;
        F.k[id].pending = 0; F.k[id].down = 1;   /* не отправилось, пускаем как есть */
    }
    return CallNextHookEx(NULL, code, wp, lp);
}
/* пример настроек, создаётся при первом запуске */
static const char template_ini[] =
    "; Настройки KeyFilter. Строки с ; в начале это пояснения, программа их не читает.\n"
    "; Поменял что-то: сохрани файл, закрой программу через трей и запусти снова.\n"
    "\n"
    "[filter]\n"
    "; задержка для обычных клавиш в мс (0-200). всё ещё двоит? ставь 50\n"
    "delay_ms=30\n"
    "; фильтр на W A S D и войс-чат: 0 выкл, 1 вкл\n"
    "game_filter=0\n"
    "wasd_ms=30\n"
    "; кнопка войс-чата: 2D это X, 2F это V, 14 это T\n"
    "voice_key=2D\n"
    "\n"
    "[keys]\n"
    "; своя задержка для отдельной клавиши. чтобы включить, убери ; перед строкой\n"
    "; пробел двоит, ставим ему 50:\n"
    ";39=50\n"
    "; буква E, 40 мс:\n"
    ";12=40\n"
    "; Enter вообще не трогать:\n"
    ";1C=0\n"
    "; код своей клавиши смотри в меню трея: \"последняя клавиша\"\n";
static void create_config(void) {
    if (GetFileAttributesW(ini) != INVALID_FILE_ATTRIBUTES) return;
    FILE *f = _wfopen(ini, L"wt");
    if (f) { fputs(template_ini, f); fclose(f); }
}
static int read_ms(const wchar_t *key, int def) {
    int v = (int)GetPrivateProfileIntW(L"filter", key, def, ini);
    return v >= 0 && v <= 200 ? v : def;
}
static void load_config(void) {
    static const int wasd[] = {0x11, 0x1E, 0x1F, 0x20};
    other_ms = read_ms(L"delay_ms", 30);
    wasd_ms = read_ms(L"wasd_ms", 30);
    if (!wasd_ms) wasd_ms = 30;
    game_filter = GetPrivateProfileIntW(L"filter", L"game_filter", 0, ini) == 1;
    wchar_t key[16];
    GetPrivateProfileStringW(L"filter", L"voice_key", L"2D", key, 16, ini);
    voice_key = (int)wcstoul(key, NULL, 16);
    if (voice_key < 0 || voice_key >= NKEYS) voice_key = 0x2D;
    for (int i = 0; i < NKEYS; i++) F.delay[i] = other_ms * 1000;
    for (int i = 0; i < 4; i++) F.delay[wasd[i]] = game_filter ? wasd_ms * 1000 : 0;
    if (voice_key) F.delay[voice_key] = game_filter ? wasd_ms * 1000 : 0;
    static wchar_t buf[16384];
    GetPrivateProfileSectionW(L"keys", buf, 16384, ini);
    for (wchar_t *p = buf; *p; p += wcslen(p) + 1) {
        unsigned id; int ms;
        if (swscanf(p, L"%x=%d", &id, &ms) == 2 && id < NKEYS && ms >= 0 && ms <= 200)
            F.delay[id] = ms * 1000;
    }
}
static void toggle(void) {
    release(KF_HELD);
    enabled = !enabled;
}
static void toggle_game_filter(HWND w) {
    if (!game_filter) {
        release(KF_PENDING);
        menu_open = 1;
        int answer = MessageBoxW(w,
            L"Если вы играете в игры, это может помешать прохождению и управлению, "
            L"а ещё голосовому чату.\n\nВключить?",
            L"Внимание", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2 | MB_TOPMOST | MB_SETFOREGROUND);
        menu_open = 0;
        if (answer != IDYES) return;
    }
    WritePrivateProfileStringW(L"filter", L"game_filter", game_filter ? L"0" : L"1", ini);
    release(KF_PENDING);
    load_config();
}
static void add_presets(HMENU parent, const wchar_t *title, const int *v, int base, int current, UINT flags) {
    HMENU sub = CreatePopupMenu();
    wchar_t s[32];
    for (int i = 0; i < 4; i++) {
        swprintf(s, 32, L"%d мс", v[i]);
        AppendMenuW(sub, current == v[i] ? MF_CHECKED : 0, base + v[i], s);
    }
    AppendMenuW(parent, MF_POPUP | flags, (UINT_PTR)sub, title);
}
static void show_menu(HWND w) {
    static const int wasd[] = {10, 20, 30, 50}, other[] = {20, 30, 50, 80};
    if (menu_open) return;
    HMENU m = CreatePopupMenu();
    wchar_t s[96];
    swprintf(s, 96, L"Отсеяно: %lu, последняя клавиша: %X", F.blocked, F.last);
    AppendMenuW(m, MF_GRAYED, 0, s);
    AppendMenuW(m, enabled ? MF_CHECKED : 0, 1, L"Фильтр включён (Ctrl+Alt+F12)");
    AppendMenuW(m, game_filter ? MF_CHECKED : 0, 3,
                voice_key == 0x2D ? L"Фильтровать W A S D и X" : L"Фильтровать W A S D и войс-чат");
    add_presets(m, L"Интервал для них", wasd, 1000, wasd_ms, game_filter ? 0 : MF_GRAYED);
    add_presets(m, L"Интервал остальных клавиш", other, 2000, other_ms, 0);
    AppendMenuW(m, 0, 2, L"Выход");
    POINT p; GetCursorPos(&p);
    release(KF_PENDING);
    menu_open = 1;
    SetForegroundWindow(w);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, w, NULL);
    menu_open = 0;
    DestroyMenu(m);
    if (cmd == 1) toggle();
    else if (cmd == 2) PostQuitMessage(0);
    else if (cmd == 3) toggle_game_filter(w);
    else if (cmd >= 1000) {
        swprintf(s, 96, L"%d", cmd % 1000);
        WritePrivateProfileStringW(L"filter", cmd < 2000 ? L"wasd_ms" : L"delay_ms", s, ini);
        load_config();
    }
}
static LRESULT CALLBACK wndproc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TRAY && (lp == WM_RBUTTONUP || lp == WM_LBUTTONUP)) { show_menu(w); return 0; }
    if (msg == WM_HOTKEY) { toggle(); MessageBeep(enabled ? MB_OK : MB_ICONHAND); return 0; }
    if (msg == WM_ENDSESSION && wp) { release_on_exit(); return 0; }
    if (msg == WM_WTSSESSION_CHANGE && wp == WTS_SESSION_UNLOCK) { release(KF_HELD); return 0; }
    if (msg == WM_POWERBROADCAST && wp == PBT_APMRESUMEAUTOMATIC) { release(KF_HELD); return TRUE; }
    if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
    if (taskbar_msg && msg == taskbar_msg) { Shell_NotifyIconW(NIM_ADD, &nid); return 0; }
    return DefWindowProcW(w, msg, wp, lp);
}
int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show) {
    (void)prev; (void)cmd; (void)show;
    CreateMutexW(NULL, FALSE, L"KeyChatterFilterMutex");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    GetModuleFileNameW(NULL, ini, MAX_PATH);
    wchar_t *slash = wcsrchr(ini, L'\\');
    if (!slash || slash - ini + 16 >= MAX_PATH) return 1;
    wcscpy(slash + 1, L"keyfilter.ini");
    create_config();
    load_config();

    WNDCLASSW wc = {0};
    wc.lpfnWndProc = wndproc; wc.hInstance = inst; wc.lpszClassName = L"KeyChatterFilter";
    RegisterClassW(&wc);
    HWND w = CreateWindowW(wc.lpszClassName, L"", 0, 0, 0, 0, 0, NULL, NULL, inst, NULL);
    HHOOK h = SetWindowsHookExW(WH_KEYBOARD_LL, hook, inst, 0);
    if (!w || !h) { MessageBoxW(NULL, L"Не удалось установить перехват клавиатуры.", L"KeyFilter", MB_ICONERROR); return 1; }
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    RegisterHotKey(w, 1, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_F12);

    nid.cbSize = sizeof(nid); nid.hWnd = w; nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP; nid.uCallbackMessage = WM_TRAY;
    nid.hIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    wcscpy(nid.szTip, L"KeyFilter");
    Shell_NotifyIconW(NIM_ADD, &nid);
    timeBeginPeriod(1);
    taskbar_msg = RegisterWindowMessageW(L"TaskbarCreated");
    SetUnhandledExceptionFilter(on_crash);
    WTSRegisterSessionNotification(w, NOTIFY_FOR_THIS_SESSION);
    HWINEVENTHOOK fg = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, NULL,
                                       on_foreground, 0, 0, WINEVENT_OUTOFCONTEXT);

    MSG m;
    for (;;) {
        release(KF_EXPIRED);
        DWORD wait = INFINITE;
        uint64_t due, now = now_us();
        if (kf_next(&F, &due)) wait = due <= now ? 0 : (DWORD)((due - now + 999) / 1000);
        MsgWaitForMultipleObjectsEx(0, NULL, wait, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) goto done;
            TranslateMessage(&m); DispatchMessageW(&m);
        }
    }
done:
    UnhookWindowsHookEx(h);
    if (fg) UnhookWinEvent(fg);
    release_on_exit();
    WTSUnRegisterSessionNotification(w);
    Shell_NotifyIconW(NIM_DELETE, &nid);
    timeEndPeriod(1);
    return 0;
}
