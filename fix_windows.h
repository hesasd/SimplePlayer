#pragma once
/**
 * fix_windows.h — 必须在所有其他头文件之前被强制包含
 *
 * 解决 Windows SDK 10.0.26100 中 GL.h 与 windows.h 的 WINGDIAPI/APIENTRY 宏冲突：
 *   GL.h:    #define WINGDIAPI            (空)
 *   windows.h: #define WINGDIAPI __declspec(dllimport)
 *   → 预处理器展开为 "int __declspec(dllimport) void"，报错 "void 前应有 ;"
 *
 * 解法：两边都强制为空。include guard 确保只生效一次。
 */
#ifndef WINGDIAPI_APIENTRY_FIXED
#define WINGDIAPI_APIENTRY_FIXED 1

#ifndef WINGDIAPI
#define WINGDIAPI
#endif

#ifndef APIENTRY
#define APIENTRY
#endif

#endif
