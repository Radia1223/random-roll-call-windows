/* =====================================================================
   admin.h
   ===================================================================== */
#ifndef CHOUXUEHAO_ADMIN_H
#define CHOUXUEHAO_ADMIN_H

#include <windows.h>

void Admin_Open(HWND owner);   /* 打开管理窗口（单例，已开则置前） */
bool Admin_IsOpen();
HWND Admin_Hwnd();             /* 供主消息循环做 IsDialogMessage */
/* Ctrl+滚轮缩放管理界面（浏览器式）。delta 为 WM_MOUSEWHEEL 的滚轮增量（±120 的倍数）。
   由主消息循环在分发前拦截调用——子控件（ListView/Edit）会把滚轮吃掉，父窗口收不到。 */
void Admin_Zoom(int delta);
/* 主循环每帧调一次，处理「延迟合并」的缩放重建（不调用则缩放不会生效） */
void Admin_Tick();

#endif
