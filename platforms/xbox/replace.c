#include "replace.h"
#ifdef HOST
#include <stdio.h>
#else
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>
#endif

bool replace_file(const char *source, const char *destination)
{
#ifdef HOST
    return !rename(source, destination);
#else
    // nxdk's MoveFileA only renames to an unused name.
    ANSI_STRING source_name;
    RtlInitAnsiString(&source_name, source);
    OBJECT_ATTRIBUTES attrs;
    InitializeObjectAttributes(&attrs, &source_name, OBJ_CASE_INSENSITIVE, ObDosDevicesDirectory(), NULL);
    IO_STATUS_BLOCK io;
    HANDLE file;
    NTSTATUS status = NtOpenFile(&file, DELETE | SYNCHRONIZE, &attrs, &io, FILE_SHARE_READ,
                                 FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(status))
        return false;
    FILE_RENAME_INFORMATION move = {.ReplaceIfExists = TRUE, .RootDirectory = ObDosDevicesDirectory()};
    RtlInitAnsiString(&move.FileName, destination);
    status = NtSetInformationFile(file, &io, &move, sizeof(move), FileRenameInformation);
    NtClose(file);
    return NT_SUCCESS(status);
#endif
}
