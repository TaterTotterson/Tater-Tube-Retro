#ifndef TATER_XBOX360_FILE_OPS_H
#define TATER_XBOX360_FILE_OPS_H

#include <stdbool.h>

bool file_folder(const char *path);
const char *file_copy_into(const char *source, const char *folder);
const char *file_delete_path(const char *path);

#endif
