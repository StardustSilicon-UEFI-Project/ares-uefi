// Small WinPE desktop: icons, taskbar, start menu and file manager in one exe.
// Uses only plain Win32, because WinPE has no explorer.exe or explorerframe.dll.
// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <algorithm>
#include <string>
#include <vector>

using std::wstring;

enum { BAR_H = 40, START_W = 90, CLOCK_W = 80, TASK_W = 170, ICON_W = 96, ICON_H = 84 };
enum { ID_UP = 100, ID_PATH, ID_LIST, ID_STATUS, ID_GO,
       CM_OPEN = 200, CM_COPY, CM_CUT, CM_PASTE, CM_DELETE, CM_RENAME, CM_NEWDIR, CM_REFRESH,
       CM_APP = 300, CM_REBOOT = 400, CM_SHUTDOWN };

struct App { const wchar_t *name, *file, *args; };
static const App kApps[] = {
  { L"This PC", nullptr, nullptr },
  { L"Command Prompt", L"cmd.exe", nullptr },
  { L"Notepad", L"notepad.exe", nullptr },
  { L"Task Manager", L"taskmgr.exe", nullptr },
  { L"Registry Editor", L"regedit.exe", nullptr },
};
static const int kAppCount = sizeof(kApps) / sizeof(kApps[0]);

static HINSTANCE gInst;
static HWND gDesktop, gBar;
static HFONT gFont;
static HICON gIcons[kAppCount];
static int gSelected = 0;
static std::vector<HWND> gTasks;
static std::vector<wstring> gClip;   // File clipboard, shared by all windows.
static bool gCut;

// ---------------------------------------------------------------- file manager

struct Item { wstring name; bool dir; ULONGLONG size; FILETIME time; };
struct Files { wstring path; std::vector<Item> items; HWND up, edit, go, list, status; };

static wstring Join(const wstring &dir, const wstring &name) {
  if (dir.empty()) return name;
  return dir.back() == L'\\' ? dir + name : dir + L"\\" + name;
}

static wstring SizeText(ULONGLONG n) {
  wchar_t b[32];
  if (n >= 1ull << 30) swprintf(b, 32, L"%.1f GB", n / 1073741824.0);
  else if (n >= 1 << 20) swprintf(b, 32, L"%.1f MB", n / 1048576.0);
  else swprintf(b, 32, L"%llu KB", (n + 1023) / 1024);
  return b;
}

static int IconIndex(const wstring &name, bool dir, bool drive) {
  SHFILEINFOW fi = {};
  UINT flags = SHGFI_SYSICONINDEX | SHGFI_SMALLICON | (drive ? 0 : SHGFI_USEFILEATTRIBUTES);
  SHGetFileInfoW(name.c_str(), dir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL, &fi, sizeof fi, flags);
  return fi.iIcon;
}

static bool Load(HWND w, Files *f, wstring path) {
  std::vector<Item> items;
  if (path.empty()) {
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; i++) {
      if (!(mask >> i & 1)) continue;
      wstring d = { wchar_t(L'A' + i), L':', L'\\' };
      ULARGE_INTEGER avail = {}, total = {}, unused;
      GetDiskFreeSpaceExW(d.c_str(), &avail, &total, &unused);
      items.push_back({ d, true, total.QuadPart, {} });
    }
  } else {
    if (path.size() == 2 && path[1] == L':') path += L'\\';
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Join(path, L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
      DWORD e = GetLastError();
      if (e != ERROR_FILE_NOT_FOUND) {
        wchar_t m[600];
        swprintf(m, 600, L"Cannot open %.500ls (error %lu)", path.c_str(), e);
        MessageBoxW(w, m, L"Files", MB_ICONWARNING);
        SetWindowTextW(f->edit, f->path.empty() ? L"This PC" : f->path.c_str());
        return false;
      }
    } else {
      do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        items.push_back({ fd.cFileName, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0,
                          (ULONGLONG)fd.nFileSizeHigh << 32 | fd.nFileSizeLow, fd.ftLastWriteTime });
      } while (FindNextFileW(h, &fd));
      FindClose(h);
    }
    std::sort(items.begin(), items.end(), [](const Item &a, const Item &b) {
      return a.dir != b.dir ? a.dir : lstrcmpiW(a.name.c_str(), b.name.c_str()) < 0; });
  }
  f->path = path;
  f->items.swap(items);
  SendMessageW(f->list, WM_SETREDRAW, FALSE, 0);
  ListView_DeleteAllItems(f->list);
  for (size_t i = 0; i < f->items.size(); i++) {
    const Item &it = f->items[i];
    LVITEMW v = {};
    v.mask = LVIF_TEXT | LVIF_IMAGE;
    v.iItem = (int)i;
    v.pszText = (LPWSTR)it.name.c_str();
    v.iImage = IconIndex(it.name, it.dir, path.empty());
    SendMessageW(f->list, LVM_INSERTITEMW, 0, (LPARAM)&v);
    auto sub = [&](int c, const wstring &s) {
      LVITEMW t = {}; t.iSubItem = c; t.pszText = (LPWSTR)s.c_str();
      SendMessageW(f->list, LVM_SETITEMTEXTW, i, (LPARAM)&t); };
    if (!it.dir || path.empty()) sub(1, SizeText(it.size));
    if (!path.empty()) {
      FILETIME lt; SYSTEMTIME st; wchar_t b[40];
      FileTimeToLocalFileTime(&it.time, &lt); FileTimeToSystemTime(&lt, &st);
      swprintf(b, 40, L"%04d-%02d-%02d %02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
      sub(2, b);
    }
  }
  SendMessageW(f->list, WM_SETREDRAW, TRUE, 0);
  InvalidateRect(f->list, nullptr, TRUE);
  ListView_SetItemState(f->list, 0, LVIS_FOCUSED | LVIS_SELECTED, LVIS_FOCUSED | LVIS_SELECTED);
  const wchar_t *title = path.empty() ? L"This PC" : path.c_str();
  SetWindowTextW(w, title);
  SetWindowTextW(f->edit, title);
  wchar_t s[64];
  swprintf(s, 64, L"  %zu items", f->items.size());
  SetWindowTextW(f->status, s);
  return true;
}

static std::vector<wstring> Selection(Files *f) {
  std::vector<wstring> out;
  for (int i = -1; (i = ListView_GetNextItem(f->list, i, LVNI_SELECTED)) >= 0;)
    out.push_back(Join(f->path, f->items[i].name));
  return out;
}

static void FileOp(HWND w, UINT op, const std::vector<wstring> &from, const wstring &to) {
  wstring list;
  for (auto &s : from) { list += s; list.push_back(0); }
  list.push_back(0);
  wstring dest = to; dest.push_back(0);
  SHFILEOPSTRUCTW o = { w, op, list.c_str(), to.empty() ? nullptr : dest.c_str(), FOF_NOCONFIRMMKDIR };
  if (op == FO_COPY) o.fFlags |= FOF_RENAMEONCOLLISION;
  if (op == FO_DELETE) o.fFlags |= FOF_NOCONFIRMATION;  // Asked by the caller.
  int r = SHFileOperationW(&o);
  if (r && !o.fAnyOperationsAborted) {
    wchar_t m[80]; swprintf(m, 80, L"Operation failed (code 0x%x)", r);
    MessageBoxW(w, m, L"Files", MB_ICONERROR);
  }
}

static void Launch(const wchar_t *file, const wchar_t *args, const wchar_t *dir) {
  INT_PTR r = (INT_PTR)ShellExecuteW(gDesktop, nullptr, file, args, dir, SW_SHOWNORMAL);
  if (r <= 32) {
    // No file association in WinPE for most types; Notepad shows at least text.
    if (r == SE_ERR_NOASSOC || r == SE_ERR_ASSOCINCOMPLETE) {
      wstring q = wstring(L"\"") + file + L"\"";
      ShellExecuteW(gDesktop, nullptr, L"notepad.exe", q.c_str(), dir, SW_SHOWNORMAL);
      return;
    }
    wchar_t m[400]; swprintf(m, 400, L"Cannot start %.300ls (code %d)", file, (int)r);
    MessageBoxW(nullptr, m, L"Stardust Shell", MB_ICONERROR);
  }
}

static void OpenItem(HWND w, Files *f) {
  int i = ListView_GetNextItem(f->list, -1, LVNI_FOCUSED);
  if (i < 0 || i >= (int)f->items.size()) return;
  wstring p = Join(f->path, f->items[i].name);
  if (f->items[i].dir) Load(w, f, p);
  else Launch(p.c_str(), nullptr, f->path.c_str());
}

static void GoUp(HWND w, Files *f) {
  if (f->path.empty()) return;
  if (f->path.size() <= 3) { Load(w, f, L""); return; }
  wstring p = f->path;
  if (p.back() == L'\\') p.pop_back();
  size_t s = p.rfind(L'\\');
  Load(w, f, s == wstring::npos ? L"" : p.substr(0, s <= 2 ? 3 : s));
}

static void FileCommand(HWND w, Files *f, int id) {
  bool real = !f->path.empty();
  std::vector<wstring> sel = Selection(f);
  switch (id) {
  case ID_UP: GoUp(w, f); break;
  case CM_OPEN: OpenItem(w, f); break;
  case ID_GO: {
    wchar_t b[1024]; GetWindowTextW(f->edit, b, 1024);
    Load(w, f, wcscmp(b, L"This PC") ? b : L"");
    SetFocus(f->list);
    break; }
  case CM_COPY: case CM_CUT:
    if (real && !sel.empty()) { gClip = sel; gCut = id == CM_CUT; }
    break;
  case CM_PASTE:
    if (real && !gClip.empty()) {
      FileOp(w, gCut ? FO_MOVE : FO_COPY, gClip, f->path);
      if (gCut) gClip.clear();
      Load(w, f, f->path);
    }
    break;
  case CM_DELETE:
    if (real && !sel.empty()) {
      wchar_t m[80]; swprintf(m, 80, L"Permanently delete %zu item(s)?", sel.size());
      if (MessageBoxW(w, m, L"Delete", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
        FileOp(w, FO_DELETE, sel, L"");
        Load(w, f, f->path);
      }
    }
    break;
  case CM_RENAME: {
    int i = ListView_GetNextItem(f->list, -1, LVNI_FOCUSED);
    if (real && i >= 0) { SetFocus(f->list); ListView_EditLabel(f->list, i); }
    break; }
  case CM_NEWDIR:
    if (real) {
      wstring p; int n = 1;
      do { p = Join(f->path, n == 1 ? L"New folder" : L"New folder " + std::to_wstring(n)); }
      while (!CreateDirectoryW(p.c_str(), nullptr) && GetLastError() == ERROR_ALREADY_EXISTS && ++n < 100);
      Load(w, f, f->path);
    }
    break;
  case CM_REFRESH: Load(w, f, f->path); break;
  }
}

static LRESULT CALLBACK PathProc(HWND w, UINT m, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
  if (m == WM_KEYDOWN && wp == VK_RETURN) { SendMessageW(GetParent(w), WM_COMMAND, ID_GO, 0); return 0; }
  if (m == WM_CHAR && wp == VK_RETURN) return 0;
  return DefSubclassProc(w, m, wp, lp);
}

static LRESULT CALLBACK FilesProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  Files *f = (Files *)GetWindowLongPtrW(w, GWLP_USERDATA);
  switch (m) {
  case WM_CREATE: {
    f = new Files();
    SetWindowLongPtrW(w, GWLP_USERDATA, (LONG_PTR)f);
    auto child = [&](const wchar_t *c, const wchar_t *t, DWORD st, DWORD ex, int id) {
      HWND h = CreateWindowExW(ex, c, t, WS_CHILD | WS_VISIBLE | st, 0, 0, 0, 0, w, (HMENU)(INT_PTR)id, gInst, nullptr);
      SendMessageW(h, WM_SETFONT, (WPARAM)gFont, TRUE);
      return h; };
    f->up = child(L"BUTTON", L"Up", WS_TABSTOP, 0, ID_UP);
    f->edit = child(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, ID_PATH);
    f->go = child(L"BUTTON", L"Go", WS_TABSTOP, 0, ID_GO);
    f->list = child(WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT | LVS_SHOWSELALWAYS | LVS_EDITLABELS | LVS_SHAREIMAGELISTS, 0, ID_LIST);
    f->status = child(L"STATIC", L"", SS_CENTERIMAGE, 0, ID_STATUS);
    SetWindowSubclass(f->edit, PathProc, 1, 0);
    ListView_SetExtendedListViewStyle(f->list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    SHFILEINFOW fi = {};
    HIMAGELIST il = (HIMAGELIST)SHGetFileInfoW(L"x", FILE_ATTRIBUTE_NORMAL, &fi, sizeof fi,
        SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES);
    ListView_SetImageList(f->list, il, LVSIL_SMALL);
    const wchar_t *names[] = { L"Name", L"Size", L"Modified" };
    int widths[] = { 340, 90, 150 };
    for (int i = 0; i < 3; i++) {
      LVCOLUMNW c = {}; c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
      c.fmt = i == 1 ? LVCFMT_RIGHT : LVCFMT_LEFT; c.cx = widths[i]; c.pszText = (LPWSTR)names[i];
      SendMessageW(f->list, LVM_INSERTCOLUMNW, i, (LPARAM)&c);
    }
    Load(w, f, L"");
    return 0; }
  case WM_SIZE: {
    int W = LOWORD(lp), H = HIWORD(lp);
    MoveWindow(f->up, 4, 4, 48, 26, TRUE);
    MoveWindow(f->edit, 56, 4, std::max(0, W - 112), 26, TRUE);
    MoveWindow(f->go, W - 52, 4, 48, 26, TRUE);
    MoveWindow(f->list, 0, 34, W, std::max(0, H - 56), TRUE);
    MoveWindow(f->status, 0, H - 22, W, 22, TRUE);
    return 0; }
  case WM_SETFOCUS: SetFocus(f->list); return 0;
  case WM_COMMAND: FileCommand(w, f, LOWORD(wp)); return 0;
  case WM_NOTIFY: {
    NMHDR *n = (NMHDR *)lp;
    if (n->idFrom != ID_LIST) break;
    if (n->code == NM_DBLCLK || n->code == NM_RETURN) { OpenItem(w, f); return 0; }
    if (n->code == LVN_BEGINLABELEDITW) return f->path.empty();
    if (n->code == LVN_ENDLABELEDITW) {
      NMLVDISPINFOW *d = (NMLVDISPINFOW *)lp;
      if (!d->item.pszText || !*d->item.pszText) return FALSE;
      Item &it = f->items[d->item.iItem];
      if (!MoveFileW(Join(f->path, it.name).c_str(), Join(f->path, d->item.pszText).c_str())) {
        MessageBoxW(w, L"Rename failed", L"Files", MB_ICONERROR);
        return FALSE;
      }
      it.name = d->item.pszText;
      return TRUE;
    }
    if (n->code == LVN_KEYDOWN) {
      bool ctrl = GetKeyState(VK_CONTROL) < 0;
      switch (((NMLVKEYDOWN *)lp)->wVKey) {
      case VK_BACK: GoUp(w, f); break;
      case VK_DELETE: FileCommand(w, f, CM_DELETE); break;
      case VK_F2: FileCommand(w, f, CM_RENAME); break;
      case VK_F5: FileCommand(w, f, CM_REFRESH); break;
      case 'C': if (ctrl) FileCommand(w, f, CM_COPY); break;
      case 'X': if (ctrl) FileCommand(w, f, CM_CUT); break;
      case 'V': if (ctrl) FileCommand(w, f, CM_PASTE); break;
      }
    }
    break; }
  case WM_CONTEXTMENU: {
    if ((HWND)wp != f->list) break;
    POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    if (p.x == -1 && p.y == -1) { p = { 40, 60 }; ClientToScreen(f->list, &p); }
    UINT one = Selection(f).empty() ? MF_GRAYED : 0, real = f->path.empty() ? MF_GRAYED : 0;
    HMENU h = CreatePopupMenu();
    AppendMenuW(h, one, CM_OPEN, L"Open");
    AppendMenuW(h, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(h, one | real, CM_COPY, L"Copy");
    AppendMenuW(h, one | real, CM_CUT, L"Cut");
    AppendMenuW(h, real | (gClip.empty() ? MF_GRAYED : 0), CM_PASTE, L"Paste");
    AppendMenuW(h, one | real, CM_DELETE, L"Delete");
    AppendMenuW(h, one | real, CM_RENAME, L"Rename");
    AppendMenuW(h, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(h, real, CM_NEWDIR, L"New folder");
    AppendMenuW(h, 0, CM_REFRESH, L"Refresh");
    TrackPopupMenu(h, TPM_RIGHTBUTTON, p.x, p.y, 0, w, nullptr);
    DestroyMenu(h);
    return 0; }
  case WM_NCDESTROY:
    SetWindowLongPtrW(w, GWLP_USERDATA, 0);
    delete f;
    return 0;
  }
  return f || m == WM_NCCREATE ? DefWindowProcW(w, m, wp, lp) : DefWindowProcW(w, m, wp, lp);
}

static void OpenFiles() {
  static int n;
  RECT r; SystemParametersInfoW(SPI_GETWORKAREA, 0, &r, 0);
  int off = 24 * (n++ % 5), W = r.right - r.left, H = r.bottom - r.top;
  CreateWindowExW(0, L"StardustFiles", L"This PC", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VISIBLE,
                  r.left + W / 4 + off, r.top + 16 + off, std::min(W * 5 / 8, 900), H * 3 / 4, nullptr, nullptr, gInst, nullptr);
}

static void StartApp(int i) {
  if (!kApps[i].file) OpenFiles();
  else Launch(kApps[i].file, kApps[i].args, L"X:\\");
}

// --------------------------------------------------------------------- desktop

static RECT IconRect(int i) {
  RECT d; GetClientRect(gDesktop, &d);
  int rows = std::max(1, int(d.bottom - BAR_H - 12) / ICON_H);
  RECT r = { 12 + i / rows * ICON_W, 12 + i % rows * ICON_H, 0, 0 };
  r.right = r.left + ICON_W - 6; r.bottom = r.top + ICON_H - 6;
  return r;
}

static int HitIcon(LPARAM lp) {
  POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
  for (int i = 0; i < kAppCount; i++) { RECT r = IconRect(i); if (PtInRect(&r, p)) return i; }
  return -1;
}

static LRESULT CALLBACK DesktopProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  switch (m) {
  case WM_WINDOWPOSCHANGING: ((WINDOWPOS *)lp)->hwndInsertAfter = HWND_BOTTOM; return 0;
  case WM_ERASEBKGND: return 1;
  case WM_PAINT: {
    PAINTSTRUCT ps; HDC dc = BeginPaint(w, &ps);
    RECT r; GetClientRect(w, &r);
    for (int y = 0; y < r.bottom; y += 4) {
      int t = y * 255 / std::max(1L, r.bottom);
      RECT s = { 0, y, r.right, y + 4 };
      SetDCBrushColor(dc, RGB(16 + t / 12, 40 + t / 5, 90 + t / 3));
      FillRect(dc, &s, (HBRUSH)GetStockObject(DC_BRUSH));
    }
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    HGDIOBJ old = SelectObject(dc, gFont);
    for (int i = 0; i < kAppCount; i++) {
      RECT b = IconRect(i);
      if (i == gSelected) {
        SetDCBrushColor(dc, RGB(70, 120, 190));
        FillRect(dc, &b, (HBRUSH)GetStockObject(DC_BRUSH));
      }
      DrawIconEx(dc, b.left + (b.right - b.left - 32) / 2, b.top + 8, gIcons[i], 32, 32, 0, nullptr, DI_NORMAL);
      RECT t = { b.left, b.top + 44, b.right, b.bottom };
      DrawTextW(dc, kApps[i].name, -1, &t, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
    }
    RECT t = { 0, r.bottom - BAR_H - 30, r.right - 14, r.bottom - BAR_H - 8 };
    DrawTextW(dc, L"StardustSilicon\x00B2 PE  |  ares  |  ARM64", -1, &t, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, old);
    EndPaint(w, &ps);
    return 0; }
  case WM_LBUTTONDOWN: gSelected = HitIcon(lp); SetFocus(w); InvalidateRect(w, nullptr, FALSE); return 0;
  case WM_LBUTTONDBLCLK: { int i = HitIcon(lp); if (i >= 0) StartApp(i); return 0; }
  case WM_KEYDOWN:
    if (wp == VK_DOWN || wp == VK_RIGHT) gSelected = (gSelected + 1) % kAppCount;
    else if (wp == VK_UP || wp == VK_LEFT) gSelected = (std::max(gSelected, 0) + kAppCount - 1) % kAppCount;
    else if (wp == VK_RETURN && gSelected >= 0) StartApp(gSelected);
    InvalidateRect(w, nullptr, FALSE);
    return 0;
  case WM_CLOSE: return 0;
  }
  return DefWindowProcW(w, m, wp, lp);
}

// --------------------------------------------------------------------- taskbar

static BOOL CALLBACK CollectTask(HWND h, LPARAM lp) {
  if (h == gDesktop || h == gBar || !IsWindowVisible(h) || GetWindow(h, GW_OWNER) ||
      (GetWindowLongW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) || !GetWindowTextLengthW(h)) return TRUE;
  ((std::vector<HWND> *)lp)->push_back(h);
  return TRUE;
}

static void Power(HWND w, bool reboot) {
  if (MessageBoxW(w, reboot ? L"Restart now?" : L"Shut down now?", L"Power", MB_YESNO | MB_ICONQUESTION) == IDYES)
    Launch(L"wpeutil.exe", reboot ? L"reboot" : L"shutdown", nullptr);
}

static void StartMenu(HWND w) {
  HMENU h = CreatePopupMenu();
  for (int i = 0; i < kAppCount; i++) AppendMenuW(h, 0, CM_APP + i, kApps[i].name);
  AppendMenuW(h, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(h, 0, CM_REBOOT, L"Restart");
  AppendMenuW(h, 0, CM_SHUTDOWN, L"Shut down");
  RECT r; GetWindowRect(w, &r);
  SetForegroundWindow(w);
  int id = TrackPopupMenu(h, TPM_RETURNCMD | TPM_BOTTOMALIGN, r.left, r.top, 0, w, nullptr);
  DestroyMenu(h);
  if (id >= CM_APP && id < CM_APP + kAppCount) StartApp(id - CM_APP);
  else if (id == CM_REBOOT || id == CM_SHUTDOWN) Power(w, id == CM_REBOOT);
}

static int TaskWidth(int width) {
  int room = width - START_W - CLOCK_W - 8;
  return gTasks.empty() ? TASK_W : std::min<int>(TASK_W, room / (int)gTasks.size());
}

static void Place() {
  int W = GetSystemMetrics(SM_CXSCREEN), H = GetSystemMetrics(SM_CYSCREEN);
  RECT work = { 0, 0, W, H - BAR_H };
  SystemParametersInfoW(SPI_SETWORKAREA, 0, &work, 0);
  SetWindowPos(gDesktop, HWND_BOTTOM, 0, 0, W, H, SWP_NOACTIVATE);
  SetWindowPos(gBar, HWND_TOPMOST, 0, H - BAR_H, W, BAR_H, SWP_NOACTIVATE);
}

static LRESULT CALLBACK BarProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  static HWND active;
  switch (m) {
  case WM_CREATE: SetTimer(w, 1, 500, nullptr); return 0;
  case WM_TIMER: {
    std::vector<HWND> now;
    EnumWindows(CollectTask, (LPARAM)&now);
    std::vector<HWND> next;   // Keep button order stable.
    for (HWND h : gTasks) if (std::find(now.begin(), now.end(), h) != now.end()) next.push_back(h);
    for (HWND h : now) if (std::find(next.begin(), next.end(), h) == next.end()) next.push_back(h);
    gTasks.swap(next);
    HWND fg = GetForegroundWindow();
    if (fg != w) active = fg;
    InvalidateRect(w, nullptr, FALSE);
    return 0; }
  case WM_DISPLAYCHANGE: Place(); return 0;
  case WM_HOTKEY: StartMenu(w); return 0;
  case WM_ERASEBKGND: return 1;
  case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
  case WM_LBUTTONDOWN: {
    RECT r; GetClientRect(w, &r);
    int x = GET_X_LPARAM(lp);
    if (x < START_W) { StartMenu(w); return 0; }
    int i = (x - START_W - 4) / std::max(1, TaskWidth(r.right));
    if (x >= START_W + 4 && i < (int)gTasks.size()) {
      HWND h = gTasks[i];
      if (h == active && !IsIconic(h)) ShowWindowAsync(h, SW_MINIMIZE);
      else { if (IsIconic(h)) ShowWindowAsync(h, SW_RESTORE); SetForegroundWindow(h); }
    }
    return 0; }
  case WM_PAINT: {
    PAINTSTRUCT ps; HDC wdc = BeginPaint(w, &ps);
    RECT r; GetClientRect(w, &r);
    HDC dc = CreateCompatibleDC(wdc);
    HBITMAP bmp = CreateCompatibleBitmap(wdc, r.right, r.bottom);
    HGDIOBJ ob = SelectObject(dc, bmp), of = SelectObject(dc, gFont);
    HBRUSH br = (HBRUSH)GetStockObject(DC_BRUSH);
    SetDCBrushColor(dc, RGB(24, 28, 38)); FillRect(dc, &r, br);
    SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(255, 255, 255));
    RECT s = { 3, 4, START_W - 3, BAR_H - 4 };
    SetDCBrushColor(dc, RGB(40, 110, 200)); FillRect(dc, &s, br);
    DrawTextW(dc, L"Start", -1, &s, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    int tw = TaskWidth(r.right), x = START_W + 4;
    for (HWND h : gTasks) {
      wchar_t t[128]; InternalGetWindowText(h, t, 128);
      RECT b = { x + 1, 4, x + tw - 3, BAR_H - 4 };
      SetDCBrushColor(dc, h == active ? RGB(75, 85, 110) : RGB(46, 52, 68)); FillRect(dc, &b, br);
      b.left += 8; b.right -= 6;
      DrawTextW(dc, t, -1, &b, DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
      x += tw;
    }
    SYSTEMTIME st; GetLocalTime(&st);
    wchar_t c[16]; swprintf(c, 16, L"%02d:%02d:%02d", st.wHour, st.wMinute, st.wSecond);
    RECT k = { r.right - CLOCK_W, 0, r.right - 6, r.bottom };
    DrawTextW(dc, c, -1, &k, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    BitBlt(wdc, 0, 0, r.right, r.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, ob); SelectObject(dc, of);
    DeleteObject(bmp); DeleteDC(dc);
    EndPaint(w, &ps);
    return 0; }
  case WM_CLOSE: return 0;
  }
  return DefWindowProcW(w, m, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int) {
  gInst = inst;
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  INITCOMMONCONTROLSEX ic = { sizeof ic, ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES };
  InitCommonControlsEx(&ic);
  gFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Tahoma");
  for (int i = 0; i < kAppCount; i++) {
    wchar_t p[MAX_PATH] = L"";
    SHFILEINFOW fi = {};
    if (!kApps[i].file) ExtractIconExW(L"imageres.dll", -109, &gIcons[i], nullptr, 1);
    else if (SearchPathW(nullptr, kApps[i].file, nullptr, MAX_PATH, p, nullptr) &&
             SHGetFileInfoW(p, 0, &fi, sizeof fi, SHGFI_ICON | SHGFI_LARGEICON)) gIcons[i] = fi.hIcon;
    if (!gIcons[i]) gIcons[i] = LoadIconW(nullptr, IDI_APPLICATION);
  }
  WNDCLASSEXW c = { sizeof c };
  c.hInstance = inst; c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  c.style = CS_DBLCLKS; c.lpfnWndProc = DesktopProc; c.lpszClassName = L"StardustDesktop"; RegisterClassExW(&c);
  c.style = 0; c.lpfnWndProc = BarProc; c.lpszClassName = L"StardustTaskbar"; RegisterClassExW(&c);
  c.lpfnWndProc = FilesProc; c.lpszClassName = L"StardustFiles";
  c.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1); c.hIcon = gIcons[0]; RegisterClassExW(&c);

  gDesktop = CreateWindowExW(WS_EX_TOOLWINDOW, L"StardustDesktop", L"Desktop", WS_POPUP | WS_CLIPCHILDREN, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
  gBar = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"StardustTaskbar", L"Taskbar", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
  if (!gDesktop || !gBar) return 1;
  Place();
  ShowWindow(gDesktop, SW_SHOWNA);
  ShowWindow(gBar, SW_SHOWNA);
  RegisterHotKey(gBar, 1, MOD_CONTROL, VK_ESCAPE);
  OpenFiles();   // No input drivers on the phone yet, so show it without a click.

  MSG m;
  while (GetMessageW(&m, nullptr, 0, 0) > 0) {
    HWND root = GetAncestor(m.hwnd, GA_ROOT);
    // Tab moves between controls; Enter must still reach the list and the path box.
    if (m.message == WM_KEYDOWN && m.wParam == VK_TAB && root != gDesktop && root != gBar && IsDialogMessageW(root, &m)) continue;
    TranslateMessage(&m);
    DispatchMessageW(&m);
  }
  return 0;
}
