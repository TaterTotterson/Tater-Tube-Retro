#ifndef TATER_XBOX360_GOD_STORAGE_H
#define TATER_XBOX360_GOD_STORAGE_H

#define GOD_CONTENT "/Content/0000000000000000"
#define GOD_CACHE "/Tater360"

typedef struct {
    const char *root, *device, *label;
} GodDrive;

enum { GOD_DRIVE_COUNT = 4 };
extern const GodDrive god_drives[GOD_DRIVE_COUNT];

#endif
