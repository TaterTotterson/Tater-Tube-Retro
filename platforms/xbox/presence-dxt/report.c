// XBDM calls this extension again for each title. It exposes only the
// currently loaded XBE. Retro separately supplies the game or ROM name.
#include <xboxkrnl/xboxkrnl.h>

struct CommandContext;
typedef LONG (__stdcall *CommandProcessor)(const char *, char *, DWORD, struct CommandContext *);
__declspec(dllimport) LONG __stdcall DmRegisterCommandProcessor(const char *, CommandProcessor);

static LONG __stdcall report(const char *command, char *response, DWORD capacity, struct CommandContext *ctx)
{
    (void)ctx;
    static const char verb[] = "taterpresence!state";
    static const char prefix[] = "tater-presence-v1 ";
    const unsigned prefix_size = sizeof(prefix) - 1;
    for (unsigned i = 0; i < sizeof(verb); ++i)
        if (command[i] != verb[i])
            return (LONG)0x82db0007u; // Unknown command.

    const ANSI_STRING *image = XeImageFileName;
    unsigned size = image && image->Buffer ? image->Length : 0;
    if (capacity <= prefix_size || size >= capacity - prefix_size || size > 380)
        return (LONG)0x82db0005u;

    for (unsigned i = 0; i < prefix_size; ++i)
        response[i] = prefix[i];
    for (unsigned i = 0; i < size; ++i) {
        unsigned char ch = image->Buffer[i];
        if (ch < 0x20 || ch > 0x7e)
            return (LONG)0x82db0005u;
        response[prefix_size + i] = ch;
    }
    response[prefix_size + size] = 0;
    return 0x02db0000L;
}

void __stdcall DxtEntry(ULONG *unload)
{
    *unload = DmRegisterCommandProcessor("taterpresence", report) < 0;
}
