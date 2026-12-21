/* Host-only test shim. Device builds use the official SDK's inkview.h. */
#ifndef PD_TEST_INKVIEW_H
#define PD_TEST_INKVIEW_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <time.h>
typedef struct { int size; char name[64]; } ifont;
typedef struct { unsigned short width,height,depth,scanline; unsigned char data[]; } ibitmap;
void DrawBitmap(int,int,const ibitmap *);
#define BLACK 0
#define WHITE 0xffffff
#define ALIGN_LEFT 0
#define VALIGN_TOP 0
#define ALIGN_CENTER 1
#define VALIGN_MIDDLE 2
#define ICON_INFORMATION 1
#define ICON_ERROR 4
#define EVT_INIT 21
#define EVT_EXIT 22
#define EVT_SHOW 23
#define EVT_HIDE 24
#define EVT_KEYPRESS 25
#define EVT_POINTERUP 29
#define EVT_POINTERDOWN 30
#define EVT_POINTERMOVE 31
#define EVT_POINTERDRAG 44
#define EVT_POINTERCANCEL 45
#define EVT_PANEL_FRONT_LIGHT 133
#define EVT_CONFIGCHANGED 154
#define EVT_FOREGROUND 151
#define EVT_BACKGROUND 152
#define EVT_NET_CONNECTED 256
#define EVT_NET_DISCONNECTED 257
#define NET_CONNECTED 0x0f00
#define NET_WIFIREADY 0x0200
#define NET_WIFI 0x0002
#define IV_KEY_OK 10
#define IV_KEY_LEFT 19
#define IV_KEY_RIGHT 20
#define IV_KEY_MENU 23
#define IV_KEY_PREV 24
#define IV_KEY_NEXT 25
#define IV_KEY_HOME 26
#define IV_KEY_BACK 27
void FillArea(int, int, int, int, int);
void DrawRect(int, int, int, int, int);
void DrawLine(int, int, int, int, int);
void SetFont(const ifont *, int);
char *DrawTextRect(int, int, int, int, const char *, int);
void PartialUpdate(int, int, int, int);
void FullUpdate(void);
void ClearScreen(void);
void SetPanelType(int);
int GetOrientation(void);
void SetOrientation(int);
int ScreenWidth(void);
int ScreenHeight(void);
ifont *OpenFont(const char *, int, int);
void CloseFont(ifont *);
void Message(int, const char *, const char *, int);
void CloseApp(void);
void SetHardTimer(const char *, void (*)(void), int);
void ClearTimer(void (*)(void));
void InkViewMain(int (*)(int, int, int));
int GetBatteryPower(void);
int IsCharging(void);
int GetFrontlightState(void);
int GetFrontlightEnabled(void);
void SetFrontlightEnabled(int on);
void SetFrontlightState(int brightness);
int QueryNetwork(void);
int NetMgrPing(void);
int NetConnectSilent(const char *);
enum { DISCONNECTED, CONNECTING, CONNECTED };
int GetNetState(void);

int PostponeTimedPoweroff(void);
void BanSleep(int);
#define KBD_ENTEXT 1
#define KBD_PASSWORD 0x100
void OpenKeyboard(const char *, char *, int, int, void (*)(char *));

#define CONFIGPATH "/mnt/ext1/system/config"
typedef struct iconfig iconfig;
typedef struct iconfigedit iconfigedit;
iconfig *OpenConfig(const char *,iconfigedit *);
int SaveConfig(iconfig *);
void CloseConfig(iconfig *);
const char *ReadSecret(iconfig *,const char *,const char *);
void WriteSecret(iconfig *,const char *,const char *);
char *GetDeviceKey(void);
char *GetSerialNumber(void);
char *GetCurrentProfile(void);

#endif
