/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <obs-module.h>

OBS_DECLARE_MODULE()
OBS_MODULE_AUTHOR(PLUGIN_AUTHOR_NAME)
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

extern void broadcast_panel_load(void);
extern void broadcast_panel_unload(void);
extern void broadcast_register_video(void);
extern void broadcast_register_monitor(void);

bool obs_module_load(void)
{
	broadcast_register_video();
	broadcast_register_monitor();
	return true;
}

void obs_module_post_load(void)
{
	broadcast_panel_load();
}

void obs_module_unload(void)
{
	broadcast_panel_unload();
}

MODULE_EXPORT const char *obs_module_name(void)
{
	return PLUGIN_TITLE;
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return "A whole-program delay and cover hotkey for protected streaming and recording.";
}
