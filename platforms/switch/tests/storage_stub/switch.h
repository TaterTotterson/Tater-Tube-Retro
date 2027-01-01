#pragma once

#include <cstdint>

using s64 = int64_t;
using u64 = uint64_t;
using Result = int;
struct FsFileSystem {};
enum AppletType { AppletType_Application, AppletType_LibraryApplet };

inline bool R_FAILED(Result value) { return value != 0; }
FsFileSystem *fsdevGetDeviceFileSystem(const char *name);
Result fsFsGetFreeSpace(FsFileSystem *fs, const char *path, s64 *out);
AppletType appletGetAppletType();
Result appletGetCurrentApplicationId(u64 *id);
