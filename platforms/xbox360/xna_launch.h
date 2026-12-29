#ifndef TATER_XBOX360_XNA_LAUNCH_H
#define TATER_XBOX360_XNA_LAUNCH_H

// Starts the selected installed Indie package through the console's XNA title
// launcher. On success this does not return; otherwise it returns a message.
const char *xna_launch(const char *package);

#endif
