#ifndef RETRO360_ACTIVITY_PROBE_H
#define RETRO360_ACTIVITY_PROBE_H

// Loads the optional system plugin from Retro's installation directory.
// Returns a kernel status code; 0 means the loader accepted the module.
unsigned activity_probe_load(void);
unsigned activity_plugin_load_path(const char *name, const char *path);

#endif
