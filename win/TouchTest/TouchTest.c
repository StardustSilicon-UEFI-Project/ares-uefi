/* Full-screen touch check: driver state, raw HID reports and WM_POINTER, separately.
 * SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <windows.h>
#include <stdio.h>
#include <cfgmgr32.h>

static unsigned Raw, RawErr, Down, Up, Update, Mouse, MaxTogether;
static BYTE     LastRaw[32]; static UINT LastLen;
static struct { UINT32 Id; POINT P; BOOL On; } F[10];
static COLORREF Colour[] = { RGB(255,80,80), RGB(80,255,80), RGB(90,150,255), RGB(255,220,60) };

/* First events with arrival times, so gaps and false lifts are visible. */
static WCHAR Ev[54][48]; static unsigned EvN; static DWORD EvT, EvLast;
static void Event(const WCHAR *Kind, unsigned A, long X, long Y, unsigned Flags)
{
  DWORD T = GetTickCount();
  if (!EvN) EvT = T;
  EvLast = T;
  if (Kind[0] == L'M' || Kind[0] == L'R') return;   /* Count only. */
  if (EvN < 54) swprintf(Ev[EvN++], 48, L"%5lu %ls %u %ld,%ld %x", T - EvT, Kind, A, X, Y, Flags);
}

static void Pointer(HWND W, UINT M, WPARAM w)
{
  POINTER_INFO I; int k, s = -1; unsigned n = 0;
  if (!GetPointerInfo(GET_POINTERID_WPARAM(w), &I) || I.pointerType != PT_TOUCH) return;
  for (k = 0; k < 10; k++) if (F[k].On && F[k].Id == I.pointerId) s = k;
  for (k = 0; s < 0 && k < 10; k++) if (!F[k].On) s = k;
  if (s < 0) return;
  F[s].Id = I.pointerId; F[s].P = I.ptPixelLocation; ScreenToClient(W, &F[s].P);
  F[s].On = M != WM_POINTERUP;
  Event(M == WM_POINTERDOWN ? L"DN" : M == WM_POINTERUP ? L"UP" : L"MV", I.pointerId, F[s].P.x, F[s].P.y, I.pointerFlags);
  if (M == WM_POINTERDOWN) Down++; else if (M == WM_POINTERUP) Up++; else Update++;
  for (k = 0; k < 10; k++) n += F[k].On;
  if (n > MaxTogether) MaxTogether = n;
}

/* PnP status of our device and every HID child, on the right half of the screen. */
static void Devices(HDC D)
{
  static WCHAR L[65536]; WCHAR T[300], Svc[64]; WCHAR *P; int y = 8, Pass; ULONG St, Pr, N; DEVINST I;
  UINT C = 0, K; RAWINPUTDEVICELIST RL[32];
  for (Pass = 0; Pass < 1; Pass++) {
    L[0] = 0;
    if (CM_Get_Device_ID_ListW(0, L, 65536, CM_GETIDLIST_FILTER_PRESENT)) continue;
    for (P = L; *P; P += lstrlenW(P) + 1) {
      St = Pr = 0; Svc[0] = 0; N = sizeof Svc;
      if (CM_Locate_DevNodeW(&I, P, CM_LOCATE_DEVNODE_PHANTOM)) continue;
      CM_Get_DevNode_Status(&St, &Pr, I, 0);
      if (!Pr && !wcsstr(P, L"ARES0001") && !wcsstr(P, L"VHF") && wcsncmp(P, L"HID", 3)) continue;
      if (y > 400) break;
      CM_Get_DevNode_Registry_PropertyW(I, CM_DRP_SERVICE, 0, Svc, &N, 0);
      swprintf(T, 300, L"%.44ls", P); TextOutW(D, 560, y, T, lstrlenW(T)); y += 20;
      swprintf(T, 300, L"   status %08lx problem %lu svc %ls", St, Pr, Svc); TextOutW(D, 560, y, T, lstrlenW(T)); y += 20;
    }
  }
  C = 32; K = GetRawInputDeviceList(RL, &C, sizeof RL[0]);
  if (K == (UINT)-1) K = 0;
  for (C = 0; C < K && y < 480; C++) {
    RID_DEVICE_INFO Info; UINT Z = sizeof Info; Info.cbSize = Z;
    if (GetRawInputDeviceInfoW(RL[C].hDevice, RIDI_DEVICEINFO, &Info, &Z) == (UINT)-1) continue;
    if (Info.dwType == RIM_TYPEHID) swprintf(T, 300, L"raw HID %04lx:%04lx usage %02x:%02x", Info.hid.dwVendorId, Info.hid.dwProductId, Info.hid.usUsagePage, Info.hid.usUsage);
    else swprintf(T, 300, L"raw type %lu", Info.dwType);
    TextOutW(D, 560, y, T, lstrlenW(T)); y += 20;
  }
}

static void Draw(HWND W)
{
  static const WCHAR *Names[] = { L"FirstRead", L"Thread", L"VhfCreate", L"VhfStart", L"ReadStatus", L"SubmitStatus", L"Reports", L"Features", L"Ticks", L"GapMax", L"ReadMax" };
  WCHAR T[256]; int y = 8, k; HKEY K; RECT R; PAINTSTRUCT P;
  HDC S = BeginPaint(W, &P), D; HBITMAP B; 
  GetClientRect(W, &R);
  D = CreateCompatibleDC(S); B = CreateCompatibleBitmap(S, R.right, R.bottom); SelectObject(D, B);
  FillRect(D, &R, GetStockObject(BLACK_BRUSH)); SetBkMode(D, TRANSPARENT); SetTextColor(D, RGB(255,255,255));
#define LINE(...) do { swprintf(T, 256, __VA_ARGS__); TextOutW(D, 10, y, T, lstrlenW(T)); y += 22; } while (0)
  LINE(L"ARES TOUCH TEST  %ldx%ld", R.right, R.bottom);
  LINE(L"Digitizer 0x%x  max touches %d", GetSystemMetrics(SM_DIGITIZER), GetSystemMetrics(SM_MAXIMUMTOUCHES));
  LINE(L"RAW HID reports %u (register err %u)", Raw, RawErr);
  T[0] = 0; for (k = 0; k < (int)LastLen && k < 22; k++) swprintf(T + lstrlenW(T), 8, L"%02x ", LastRaw[k]);
  TextOutW(D, 10, y, T, lstrlenW(T)); y += 22;
  LINE(L"POINTER down %u update %u up %u  max together %u", Down, Update, Up, MaxTogether);
  LINE(L"MOUSE messages %u", Mouse);
  if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\AresTouchHid\\Parameters", 0, KEY_READ, &K)) {
    for (k = 0; k < 11; k++) {
      DWORD V = 0, N = 4;
      LONG E = RegQueryValueExW(K, Names[k], 0, 0, (BYTE *)&V, &N);
      if (E) LINE(L"drv %ls: missing", Names[k]); else LINE(L"drv %ls: 0x%lx", Names[k], V);
    }
    RegCloseKey(K);
  } else LINE(L"driver Parameters key missing");
  {
    /* Device enumeration is slow: refresh it every 10 s only. */
    static HDC C; static DWORD At; RECT Q = { 0, 0, 1200, 500 };
    HFONT Font = CreateFontW(13, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, L"Consolas"), Old;
    if (!C) { C = CreateCompatibleDC(S); SelectObject(C, CreateCompatibleBitmap(S, 1200, 500)); SetBkMode(C, TRANSPARENT); SetTextColor(C, RGB(255,255,255)); }
    if (!At || GetTickCount() - At > 10000) { FillRect(C, &Q, GetStockObject(BLACK_BRUSH)); Devices(C); At = GetTickCount(); }
    BitBlt(D, 560, 0, 640, 200, C, 560, 0, SRCCOPY);
    Old = SelectObject(D, Font);
    for (k = 0; k < (int)EvN; k++) TextOutW(D, 340 + k / 18 * 285, 210 + k % 18 * 15, Ev[k], lstrlenW(Ev[k]));
    SelectObject(D, Old); DeleteObject(Font);
  }
  for (k = 0; k < 10; k++) if (F[k].On) {
    HBRUSH H = CreateSolidBrush(Colour[k % 4]); SelectObject(D, H);
    Ellipse(D, F[k].P.x - 30, F[k].P.y - 30, F[k].P.x + 30, F[k].P.y + 30);
    SelectObject(D, GetStockObject(BLACK_BRUSH)); DeleteObject(H);
  }
  BitBlt(S, 0, 0, R.right, R.bottom, D, 0, 0, SRCCOPY);
  DeleteDC(D); DeleteObject(B); EndPaint(W, &P);
}

static LRESULT CALLBACK Proc(HWND W, UINT M, WPARAM w, LPARAM l)
{
  switch (M) {
    case WM_POINTERDOWN: case WM_POINTERUP: case WM_POINTERUPDATE: Pointer(W, M, w); return 0;
    case WM_MOUSEMOVE: case WM_LBUTTONDOWN: Mouse++; return 0;
    case WM_INPUT: {
      union { RAWINPUT R; BYTE B[512]; } U; UINT N = sizeof U;
      if (GetRawInputData((HRAWINPUT)l, RID_INPUT, &U, &N, sizeof(RAWINPUTHEADER)) != (UINT)-1 && U.R.header.dwType == RIM_TYPEHID) {
        Raw += U.R.data.hid.dwCount; LastLen = min(U.R.data.hid.dwSizeHid, 32); memcpy(LastRaw, U.R.data.hid.bRawData, LastLen);
        /* X column: scan time in ms from the driver. */
        if (LastLen >= 22) Event(L"RAW", LastRaw[1], (LastRaw[20] | LastRaw[21] << 8) / 10, U.R.data.hid.dwCount, LastRaw[3]);
      }
      break; }
    case WM_TIMER: if (!EvLast || GetTickCount() - EvLast > 500) InvalidateRect(W, 0, 0); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: Draw(W); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
  }
  return DefWindowProcW(W, M, w, l);
}

int WINAPI wWinMain(HINSTANCE H, HINSTANCE p, LPWSTR c, int s)
{
  WNDCLASSW C = { 0 }; MSG M; HWND W; RAWINPUTDEVICE R = { 0x0d, 4, RIDEV_INPUTSINK, 0 };
  (void)p; (void)c; (void)s;
  C.lpfnWndProc = Proc; C.hInstance = H; C.lpszClassName = L"AresTouch"; C.hCursor = LoadCursor(0, IDC_ARROW);
  RegisterClassW(&C);
  W = CreateWindowExW(WS_EX_TOPMOST, C.lpszClassName, L"touch", WS_POPUP | WS_VISIBLE, 0, 0,
                      GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), 0, 0, H, 0);
  R.hwndTarget = W;
  if (!RegisterRawInputDevices(&R, 1, sizeof R)) RawErr = GetLastError();
  SetTimer(W, 1, 250, 0);
  while (GetMessageW(&M, 0, 0, 0) > 0) { TranslateMessage(&M); DispatchMessageW(&M); }
  return 0;
}
