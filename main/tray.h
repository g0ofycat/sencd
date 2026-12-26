#ifndef SENCD_TRAY_H
#define SENCD_TRAY_H

#include <gtk/gtk.h>

typedef void (*SENCD_TRAY_CALLBACK)(gpointer user_data);

gboolean sencd_tray_start(GtkWindow *window, const char *icon_path,
		SENCD_TRAY_CALLBACK open_callback, SENCD_TRAY_CALLBACK stop_callback,
		gpointer user_data, GError **error);
void sencd_tray_stop(void);

#endif
