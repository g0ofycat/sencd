#include <gtk/gtk.h>
#include <stdint.h>
#include <stdlib.h>
#include <wchar.h>

#include "../src/commands/client_env.h"
#include "tray.h"

#ifdef _WIN32
#include <dwmapi.h>
#include <gdk/win32/gdkwin32.h>
#endif

typedef struct {
	GtkWidget *button;
	GtkWidget *ip_entry;
	GtkWidget *port_entry;
	GtkWidget *status_label;
	GtkWidget *log_view;
	GtkWidget *window;
	GtkTextBuffer *log_buffer;
	gboolean connected;
	gboolean connecting;
	gboolean tray_active;
#ifndef _WIN32
	GSubprocess *worker;
	GDataInputStream *worker_output;
	gboolean worker_had_connection;
	gboolean worker_stop_requested;
	gboolean quit_when_worker_stops;
#endif
} GUI_STATE_T;

#ifdef _WIN32
typedef struct {
	GUI_STATE_T *gui;
	char *ip;
	uint16_t port;
	int result;
} CONNECT_THREAD_DATA_T;
#endif

typedef struct {
	GUI_STATE_T *gui;
	char *message;
} LOG_EVENT_T;

static gchar *gui_executable_dir;

static const char *GUI_CSS =
	"* { font-family: \"Inconsolata\", \"Consolas\", monospace; }"
	"window { background-color: #191919; color: #d2d2d2; }"
	"headerbar, .titlebar { min-height: 40px; background: #2a2a2a; background-image: none; color: #dcdcdc; border-bottom: 1px solid #3a3a3a; box-shadow: none; }"
	"headerbar label, .titlebar label { color: #e0e0e0; }"
	".sencd-page { padding: 14px; background: #191919; }"
	".sencd-panel { background: #242424; border: 1px solid #363636; border-radius: 0; box-shadow: none; padding: 14px; }"
	".section-title { color: #a0a0a0; font-size: 0.75rem; font-weight: 700; letter-spacing: 0.08em; }"
	"entry.sencd-entry { min-height: 40px; padding: 0 12px; border: 1px solid #3b3b3b; border-radius: 0; box-shadow: none; background: #1b1b1b; color: #d2d2d2; }"
	"entry.sencd-entry:focus { border-color: #777777; box-shadow: none; }"
	"entry.sencd-entry placeholder { color: #858585; }"
	"textview.sencd-log { background: #1b1b1b; color: #d2d2d2; font-family: \"Inconsolata\", \"Consolas\", monospace; font-size: 11pt; }"
	".sencd-scroll { background: #1b1b1b; border: 1px solid #363636; border-radius: 0; box-shadow: none; }"
	".status-label { font-size: 0.95rem; font-weight: 700; }"
	".status-connected { color: #8fbd91; }"
	".status-disconnected { color: #b8b8b8; }"
	"button.connect-button { min-height: 42px; padding: 0 20px; border: 1px solid #d0d0d0; border-radius: 0; box-shadow: none; background: #c8c8c8; background-image: none; color: #1b1b1b; font-weight: 700; }"
	"button.connect-button:hover { background: #dedede; background-image: none; }"
	"button.secondary-button { min-height: 42px; padding: 0 16px; border: 1px solid #424242; border-radius: 0; box-shadow: none; background: #222222; background-image: none; color: #d2d2d2; }"
	"button.secondary-button:hover { background: #303030; background-image: none; }";

static void configure_runtime_paths(void) {
#ifdef _WIN32
	wchar_t executable_path[32768];
	DWORD path_length = GetModuleFileNameW(
		NULL, executable_path, (DWORD)G_N_ELEMENTS(executable_path));
	if (path_length == 0 || path_length >= G_N_ELEMENTS(executable_path)) {
		g_error("Unable to locate the GUI executable directory (Windows error %lu)",
				(unsigned long)GetLastError());
	}

	wchar_t *separator = wcsrchr(executable_path, L'\\');
	if (separator == NULL)
		g_error("Unable to determine the GUI executable directory");
	*separator = L'\0';

	gchar *executable_dir = g_utf16_to_utf8(
			(const gunichar2 *)executable_path, -1, NULL, NULL, NULL);
	if (executable_dir == NULL)
		g_error("Unable to convert the GUI executable directory to UTF-8");

	gui_executable_dir = executable_dir;
	gchar *schema_dir = g_build_filename(
			gui_executable_dir, "share", "glib-2.0", "schemas", NULL);
	gchar *data_dir = g_build_filename(gui_executable_dir, "share", NULL);
	g_setenv("GTK_DATA_PREFIX", gui_executable_dir, TRUE);
	g_setenv("GTK_EXE_PREFIX", gui_executable_dir, TRUE);
	g_setenv("GSETTINGS_SCHEMA_DIR", schema_dir, TRUE);
	g_setenv("XDG_DATA_DIRS", data_dir, TRUE);
	g_free(data_dir);
	g_free(schema_dir);
#else
	gchar *executable_path = g_file_read_link("/proc/self/exe", NULL);
	if (executable_path == NULL)
		g_error("Unable to locate the GUI executable path");
	gui_executable_dir = g_path_get_dirname(executable_path);
	g_free(executable_path);

	gchar *schema_dir = g_build_filename(
			gui_executable_dir, "share", "glib-2.0", "schemas", NULL);
	gchar *gtk_data_dir = g_build_filename(
			gui_executable_dir, "share", "gtk-4.0", NULL);
	if (g_file_test(schema_dir, G_FILE_TEST_IS_DIR)
			&& g_file_test(gtk_data_dir, G_FILE_TEST_IS_DIR)) {
		gchar *data_dir = g_build_filename(gui_executable_dir, "share", NULL);
		const gchar *system_data_dirs = g_getenv("XDG_DATA_DIRS");
		if (system_data_dirs == NULL || system_data_dirs[0] == '\0')
			system_data_dirs = "/usr/local/share:/usr/share";
		gchar *data_dirs = g_strconcat(data_dir, G_SEARCHPATH_SEPARATOR_S,
				system_data_dirs, NULL);
		g_setenv("GTK_DATA_PREFIX", gui_executable_dir, TRUE);
		g_setenv("GSETTINGS_SCHEMA_DIR", schema_dir, TRUE);
		g_setenv("XDG_DATA_DIRS", data_dirs, TRUE);
		g_free(data_dirs);
		g_free(data_dir);
	}
	g_free(gtk_data_dir);
	g_free(schema_dir);
#endif
}

static void configure_icon_theme(void) {
	gchar *icon_dir = g_build_filename(gui_executable_dir, "share", "icons", NULL);
	GtkIconTheme *theme = gtk_icon_theme_get_for_display(gdk_display_get_default());
	gtk_icon_theme_add_search_path(theme, icon_dir);
	g_free(icon_dir);
}

static void install_css(void) {
	GtkCssProvider *provider = gtk_css_provider_new();
#if GTK_CHECK_VERSION(4, 12, 0)
	gtk_css_provider_load_from_string(provider, GUI_CSS);
#else
	gtk_css_provider_load_from_data(provider, GUI_CSS, -1);
#endif
	gtk_style_context_add_provider_for_display(
		gdk_display_get_default(),
		GTK_STYLE_PROVIDER(provider),
		GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
	g_object_unref(provider);
}

#ifdef _WIN32
static void set_native_window_icon(HWND handle) {
	HINSTANCE instance = GetModuleHandleW(NULL);
	HICON icon_big = (HICON)LoadImageW(instance, L"sencd_client_icon",
			IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR | LR_SHARED);
	if (icon_big == NULL) {
		log_msg(WARN_MSG, CLIENT_RT,
				"Windows could not load the embedded application icon (error %lu)",
				(unsigned long)GetLastError());
		return;
	}

	HICON icon_small = (HICON)LoadImageW(instance, L"sencd_client_icon",
			IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR | LR_SHARED);
	if (icon_small == NULL) {
		log_msg(WARN_MSG, CLIENT_RT,
				"Windows could not load the embedded application icon (error %lu)",
				(unsigned long)GetLastError());
		return;
	}

	SendMessageW(handle, WM_SETICON, ICON_BIG, (LPARAM)icon_big);
	SendMessageW(handle, WM_SETICON, ICON_SMALL, (LPARAM)icon_small);
}

static void set_titlebar_color(HWND handle, DWORD attribute, COLORREF color,
		const char *attribute_name) {
	HRESULT result = DwmSetWindowAttribute(handle, attribute, &color, sizeof(color));
	if (FAILED(result))
		log_msg(WARN_MSG, CLIENT_RT,
				"Windows could not set the title bar %s color (HRESULT 0x%08lx)",
				attribute_name, (unsigned long)result);
}
#endif

#ifdef _WIN32
static void set_native_titlebar_colors(GtkWidget *window, gpointer data) {
	(void)data;
	GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));
	if (surface == NULL) {
		log_msg(WARN_MSG, CLIENT_RT, "Windows title bar surface is unavailable");
		return;
	}

	HWND handle = gdk_win32_surface_get_handle(surface);
	set_native_window_icon(handle);
	BOOL use_dark_mode = TRUE;
	HRESULT result = DwmSetWindowAttribute(
			handle, DWMWA_USE_IMMERSIVE_DARK_MODE,
			&use_dark_mode, sizeof(use_dark_mode));
	if (FAILED(result))
		result = DwmSetWindowAttribute(handle, 19, &use_dark_mode, sizeof(use_dark_mode));
	if (FAILED(result))
		log_msg(WARN_MSG, CLIENT_RT,
				"Windows could not enable the dark title bar (HRESULT 0x%08lx)",
				(unsigned long)result);

	COLORREF caption_color = RGB(42, 42, 42);
	COLORREF text_color = RGB(220, 220, 220);
	COLORREF border_color = RGB(58, 58, 58);
	set_titlebar_color(handle, DWMWA_CAPTION_COLOR, caption_color, "background");
	set_titlebar_color(handle, DWMWA_TEXT_COLOR, text_color, "text");
	set_titlebar_color(handle, DWMWA_BORDER_COLOR, border_color, "border");
}
#endif

static GtkWidget *create_panel(const char *title) {
	GtkWidget *panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	gtk_widget_add_css_class(panel, "sencd-panel");

	GtkWidget *heading = gtk_label_new(title);
	gtk_widget_add_css_class(heading, "section-title");
	gtk_label_set_xalign(GTK_LABEL(heading), 0.0f);
	gtk_box_append(GTK_BOX(panel), heading);
	return panel;
}

static void append_log_message(GUI_STATE_T *gui, const char *message) {
	GtkTextIter end;
	gtk_text_buffer_get_end_iter(gui->log_buffer, &end);
	gtk_text_buffer_insert(gui->log_buffer, &end, message, -1);
	gtk_text_buffer_insert(gui->log_buffer, &end, "\n", 1);
	gtk_text_buffer_get_end_iter(gui->log_buffer, &end);
	gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(gui->log_view), &end, 0.0, FALSE, 0.0, 1.0);
}

static void clear_log_clicked(GtkButton *button, gpointer data) {
	(void)button;
	gtk_text_buffer_set_text(GTK_TEXT_BUFFER(data), "", 0);
}

static gboolean append_log_event(gpointer data) {
	LOG_EVENT_T *event = data;
	append_log_message(event->gui, event->message);
	g_free(event->message);
	g_free(event);
	return G_SOURCE_REMOVE;
}

static void gui_log_sink(MSG_T type, const char *message, void *user) {
	(void)type;
	LOG_EVENT_T *event = g_new0(LOG_EVENT_T, 1);
	event->gui = user;
	event->message = g_strdup(message);
	if (event->message == NULL || g_idle_add(append_log_event, event) == 0) {
		g_free(event->message);
		g_free(event);
	}
}

static void show_message(GUI_STATE_T *gui, GtkMessageType type, const char *message) {
	(void)type;
	GtkWidget *dialog = gtk_window_new();
	gtk_window_set_title(GTK_WINDOW(dialog), "sencd");
	gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(gui->window));
	gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
	gtk_window_set_resizable(GTK_WINDOW(dialog), FALSE);
	gtk_window_set_default_size(GTK_WINDOW(dialog), 360, -1);

	GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 16);
	gtk_widget_set_margin_top(content, 20);
	gtk_widget_set_margin_bottom(content, 16);
	gtk_widget_set_margin_start(content, 20);
	gtk_widget_set_margin_end(content, 20);
	gtk_window_set_child(GTK_WINDOW(dialog), content);

	GtkWidget *message_label = gtk_label_new(message);
	gtk_label_set_wrap(GTK_LABEL(message_label), TRUE);
	gtk_label_set_justify(GTK_LABEL(message_label), GTK_JUSTIFY_CENTER);
	gtk_label_set_max_width_chars(GTK_LABEL(message_label), 42);
	gtk_box_append(GTK_BOX(content), message_label);

	GtkWidget *button = gtk_button_new_with_label("OK");
	gtk_widget_add_css_class(button, "connect-button");
	gtk_widget_set_size_request(button, -1, 42);
	gtk_widget_set_hexpand(button, TRUE);
	gtk_widget_set_halign(button, GTK_ALIGN_FILL);
	gtk_window_set_default_widget(GTK_WINDOW(dialog), button);
	g_signal_connect_swapped(button, "clicked",
			G_CALLBACK(gtk_window_destroy), dialog);
	gtk_box_append(GTK_BOX(content), button);

	gtk_window_present(GTK_WINDOW(dialog));
}

#ifdef _WIN32
static gboolean connect_finished(gpointer data) {
	CONNECT_THREAD_DATA_T *thread_data = data;
	GUI_STATE_T *gui = thread_data->gui;
	gui->connecting = FALSE;

	gtk_widget_set_sensitive(gui->button, TRUE);
	gtk_widget_set_sensitive(gui->ip_entry, TRUE);
	gtk_widget_set_sensitive(gui->port_entry, TRUE);

	if (thread_data->result == 0) {
		gui->connected = TRUE;
		gtk_button_set_label(GTK_BUTTON(gui->button), "Disconnect");
		gtk_label_set_text(GTK_LABEL(gui->status_label), "CONNECTED");
		gtk_widget_remove_css_class(gui->status_label, "status-disconnected");
		gtk_widget_add_css_class(gui->status_label, "status-connected");
		append_log_message(gui, "Tunnel connected.");
	} else {
		gtk_label_set_text(GTK_LABEL(gui->status_label), "DISCONNECTED");
		append_log_message(gui, "Connection failed.");
		char message[256];
		g_snprintf(message, sizeof(message), "Unable to connect to %s:%u",
				thread_data->ip, (unsigned)thread_data->port);
		show_message(gui, GTK_MESSAGE_ERROR, message);
	}

	g_free(thread_data->ip);
	g_free(thread_data);
	return G_SOURCE_REMOVE;
}

static gpointer connect_thread(gpointer data) {
	CONNECT_THREAD_DATA_T *thread_data = data;
	thread_data->result = client_controller_connect(thread_data->ip, thread_data->port);
	g_idle_add(connect_finished, thread_data);
	return NULL;
}
#else
static void worker_wait_finished(GObject *source, GAsyncResult *result, gpointer data);

static void worker_read_line(GObject *source, GAsyncResult *result, gpointer data) {
	GUI_STATE_T *gui = data;
	GError *error = NULL;
	gsize length = 0;
	gchar *line = g_data_input_stream_read_line_finish(
			G_DATA_INPUT_STREAM(source), result, &length, &error);
	if (line != NULL) {
		if (g_strcmp0(line, "SENCD_GUI_CONNECTED") == 0) {
			gui->connecting = FALSE;
			gui->connected = TRUE;
			gui->worker_had_connection = TRUE;
			gtk_widget_set_sensitive(gui->button, TRUE);
			gtk_widget_set_sensitive(gui->ip_entry, FALSE);
			gtk_widget_set_sensitive(gui->port_entry, FALSE);
			gtk_button_set_label(GTK_BUTTON(gui->button), "Disconnect");
			gtk_label_set_text(GTK_LABEL(gui->status_label), "CONNECTED");
			gtk_widget_remove_css_class(gui->status_label, "status-disconnected");
			gtk_widget_add_css_class(gui->status_label, "status-connected");
			append_log_message(gui, "Tunnel connected.");
		} else if (length > 0) {
			line[length] = '\0';
			append_log_message(gui, line);
		}
		g_free(line);
		g_data_input_stream_read_line_async(gui->worker_output,
				G_PRIORITY_DEFAULT, NULL, worker_read_line, gui);
		return;
	}

	if (error != NULL) {
		append_log_message(gui, error->message);
		g_clear_error(&error);
	}
	g_clear_object(&gui->worker_output);
	g_subprocess_wait_async(gui->worker, NULL, worker_wait_finished, gui);
}

static void worker_wait_finished(GObject *source, GAsyncResult *result, gpointer data) {
	GUI_STATE_T *gui = data;
	GError *error = NULL;
	if (!g_subprocess_wait_finish(G_SUBPROCESS(source), result, &error)) {
		append_log_message(gui, error->message);
		g_clear_error(&error);
	}

	gboolean was_connected = gui->worker_had_connection;
	if (g_subprocess_get_if_exited(gui->worker) &&
			g_subprocess_get_exit_status(gui->worker) != 0) {
		gchar *message = g_strdup_printf("Tunnel client exited with status %d.",
				g_subprocess_get_exit_status(gui->worker));
		append_log_message(gui, message);
		g_free(message);
	} else if (g_subprocess_get_if_signaled(gui->worker)) {
		gchar *message = g_strdup_printf("Tunnel client stopped by signal %d.",
				g_subprocess_get_term_sig(gui->worker));
		append_log_message(gui, message);
		g_free(message);
	}
	g_clear_object(&gui->worker);
	gui->connecting = FALSE;
	gui->connected = FALSE;
	gui->worker_had_connection = FALSE;
	gtk_widget_set_sensitive(gui->button, TRUE);
	gtk_widget_set_sensitive(gui->ip_entry, TRUE);
	gtk_widget_set_sensitive(gui->port_entry, TRUE);
	gtk_button_set_label(GTK_BUTTON(gui->button), "Connect");
	gtk_label_set_text(GTK_LABEL(gui->status_label), "DISCONNECTED");
	gtk_widget_remove_css_class(gui->status_label, "status-connected");
	gtk_widget_add_css_class(gui->status_label, "status-disconnected");

	if (was_connected)
		append_log_message(gui, "Tunnel disconnected.");
	else if (!gui->worker_stop_requested)
		show_message(gui, GTK_MESSAGE_ERROR, "Connection failed. See the output log for details.");
	gui->worker_stop_requested = FALSE;

	if (gui->quit_when_worker_stops) {
		gui->quit_when_worker_stops = FALSE;
		sencd_tray_stop();
		gui->tray_active = FALSE;
		gtk_window_destroy(GTK_WINDOW(gui->window));
	} else if (gui->tray_active) {
		sencd_tray_stop();
		gui->tray_active = FALSE;
		gtk_window_present(GTK_WINDOW(gui->window));
	}
}

static gboolean start_worker(GUI_STATE_T *gui, const char *ip, const char *port) {
	gchar *client_path = g_build_filename(gui_executable_dir, "sencd-client", NULL);
	GError *error = NULL;
	gui->worker = g_subprocess_new(
			G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE |
				G_SUBPROCESS_FLAGS_STDERR_MERGE,
			&error, client_path, "connect", ip, port, "--gui-worker", NULL);
	g_free(client_path);
	if (gui->worker == NULL) {
		show_message(gui, GTK_MESSAGE_ERROR, error->message);
		g_clear_error(&error);
		return FALSE;
	}

	gui->worker_had_connection = FALSE;
	gui->worker_stop_requested = FALSE;
	gui->worker_output = g_data_input_stream_new(
			g_subprocess_get_stdout_pipe(gui->worker));
	g_data_input_stream_read_line_async(gui->worker_output,
			G_PRIORITY_DEFAULT, NULL, worker_read_line, gui);
	return TRUE;
}

static void stop_worker(GUI_STATE_T *gui, gboolean quit_after_stop) {
	if (gui->worker == NULL)
		return;

	gui->worker_stop_requested = TRUE;
	gui->quit_when_worker_stops = quit_after_stop;
	gui->connecting = TRUE;
	const char disconnect_command[] = "disconnect\n";
	GError *error = NULL;
	if (!g_output_stream_write_all(g_subprocess_get_stdin_pipe(gui->worker),
				disconnect_command, sizeof(disconnect_command) - 1,
				NULL, NULL, &error)) {
		show_message(gui, GTK_MESSAGE_ERROR, error->message);
		g_clear_error(&error);
		g_subprocess_force_exit(gui->worker);
	}
	gtk_widget_set_sensitive(gui->button, FALSE);
	gtk_label_set_text(GTK_LABEL(gui->status_label), "DISCONNECTING");
}
#endif

static void tray_open_window(gpointer data) {
	GUI_STATE_T *gui = data;
	gtk_window_present(GTK_WINDOW(gui->window));
}

static void tray_stop_connection(gpointer data) {
	GUI_STATE_T *gui = data;
#ifdef _WIN32
	log_set_sink(NULL, NULL);
	client_controller_disconnect();
	gui->connected = FALSE;
	sencd_tray_stop();
	gui->tray_active = FALSE;
	gtk_window_destroy(GTK_WINDOW(gui->window));
#else
	stop_worker(gui, TRUE);
#endif
}

static void connect_clicked(GtkButton *button, gpointer data) {
	(void)button;
	GUI_STATE_T *gui = data;

	if (gui->connected) {
#ifdef _WIN32
		client_controller_disconnect();
		gui->connected = FALSE;
		if (gui->tray_active) {
			sencd_tray_stop();
			gui->tray_active = FALSE;
		}
		gtk_button_set_label(GTK_BUTTON(gui->button), "Connect");
		gtk_label_set_text(GTK_LABEL(gui->status_label), "DISCONNECTED");
		gtk_widget_remove_css_class(gui->status_label, "status-connected");
		gtk_widget_add_css_class(gui->status_label, "status-disconnected");
		gtk_widget_set_sensitive(gui->ip_entry, TRUE);
		gtk_widget_set_sensitive(gui->port_entry, TRUE);
		append_log_message(gui, "Tunnel disconnected.");
		return;
#else
		stop_worker(gui, FALSE);
		return;
#endif
	}

	const char *ip_text = gtk_editable_get_text(GTK_EDITABLE(gui->ip_entry));
	const char *port_text = gtk_editable_get_text(GTK_EDITABLE(gui->port_entry));
	long port = CLIENT_DEFAULT_PORT;
	if (port_text[0] != '\0') {
		char *end = NULL;
		port = strtol(port_text, &end, 10);
		if (end == port_text || *end != '\0')
			port = 0;
	}
	if (port < 1 || port > 65535) {
		show_message(gui, GTK_MESSAGE_ERROR, "Enter a valid port between 1 and 65535.");
		return;
	}

	gui->connecting = TRUE;
	gtk_widget_set_sensitive(gui->button, FALSE);
	gtk_widget_set_sensitive(gui->ip_entry, FALSE);
	gtk_widget_set_sensitive(gui->port_entry, FALSE);
	gtk_label_set_text(GTK_LABEL(gui->status_label), "CONNECTING");
	append_log_message(gui, "Connecting to server...");
#ifdef _WIN32
	CONNECT_THREAD_DATA_T *thread_data = g_new0(CONNECT_THREAD_DATA_T, 1);
	thread_data->gui = gui;
	thread_data->ip = g_strdup(ip_text[0] == '\0' ? CLIENT_DEFAULT_IP : ip_text);
	thread_data->port = (uint16_t)port;
	if (thread_data->ip == NULL) {
		g_free(thread_data);
		gui->connecting = FALSE;
		gtk_widget_set_sensitive(gui->button, TRUE);
		gtk_widget_set_sensitive(gui->ip_entry, TRUE);
		gtk_widget_set_sensitive(gui->port_entry, TRUE);
		show_message(gui, GTK_MESSAGE_ERROR, "Unable to allocate connection settings.");
		return;
	}
	GThread *thread = g_thread_new("sencd-connect", connect_thread, thread_data);
	g_thread_unref(thread);
#else
	char port_string[6];
	g_snprintf(port_string, sizeof(port_string), "%ld", port);
	if (!start_worker(gui, ip_text[0] == '\0' ? CLIENT_DEFAULT_IP : ip_text,
				port_string)) {
		gui->connecting = FALSE;
		gtk_widget_set_sensitive(gui->button, TRUE);
		gtk_widget_set_sensitive(gui->ip_entry, TRUE);
		gtk_widget_set_sensitive(gui->port_entry, TRUE);
		gtk_label_set_text(GTK_LABEL(gui->status_label), "DISCONNECTED");
	}
#endif
}

static gboolean window_close_request(GtkWindow *window, gpointer data) {
	(void)window;
	GUI_STATE_T *gui = data;
	if (gui->connecting) {
		show_message(gui, GTK_MESSAGE_INFO,
				"Wait for the current connection operation to finish before closing.");
		return TRUE;
	}
	if (gui->connected) {
		if (!gui->tray_active) {
			GError *error = NULL;
			gchar *icon_path = g_build_filename(gui_executable_dir, "share",
					"icons", "hicolor", "128x128", "apps", "sencd.png", NULL);
			gboolean started = sencd_tray_start(GTK_WINDOW(gui->window), icon_path,
					tray_open_window, tray_stop_connection, gui, &error);
			g_free(icon_path);
			if (!started) {
				show_message(gui, GTK_MESSAGE_ERROR,
						error != NULL ? error->message : "Could not create the tray icon.");
				g_clear_error(&error);
				return TRUE;
			}
			gui->tray_active = TRUE;
		}
		gtk_widget_set_visible(GTK_WIDGET(gui->window), FALSE);
		return TRUE;
	}
	log_set_sink(NULL, NULL);
	client_controller_cleanup();
	sencd_tray_stop();
	return FALSE;
}

static void activate(GtkApplication *application, gpointer data) {
	(void)data;
	GUI_STATE_T *gui = g_new0(GUI_STATE_T, 1);
	if (gui == NULL)
		return;

	gui->window = gtk_application_window_new(application);
	gtk_window_set_title(GTK_WINDOW(gui->window), "sencd interface");
	gtk_window_set_icon_name(GTK_WINDOW(gui->window), "sencd");
	gtk_window_set_default_size(GTK_WINDOW(gui->window), 900, 580);
	gtk_window_set_decorated(GTK_WINDOW(gui->window), TRUE);
	g_object_set_data_full(G_OBJECT(gui->window), "sencd-gui-state", gui, g_free);
	g_signal_connect(gui->window, "close-request", G_CALLBACK(window_close_request), gui);
#ifdef _WIN32
	g_signal_connect(gui->window, "realize", G_CALLBACK(set_native_titlebar_colors), NULL);
#endif

	GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
	gtk_widget_add_css_class(page, "sencd-page");
	gtk_window_set_child(GTK_WINDOW(gui->window), page);

	GtkWidget *content = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
	gtk_widget_set_vexpand(content, TRUE);
	gtk_box_append(GTK_BOX(page), content);

	GtkWidget *output_panel = create_panel("OUTPUT");
	gtk_widget_set_hexpand(output_panel, TRUE);
	gtk_widget_set_vexpand(output_panel, TRUE);
	gtk_box_append(GTK_BOX(content), output_panel);

	GtkWidget *scroll = gtk_scrolled_window_new();
	gtk_widget_add_css_class(scroll, "sencd-scroll");
	gtk_widget_set_hexpand(scroll, TRUE);
	gtk_widget_set_vexpand(scroll, TRUE);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
			GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
	gtk_box_append(GTK_BOX(output_panel), scroll);

	gui->log_view = gtk_text_view_new();
	gtk_widget_add_css_class(gui->log_view, "sencd-log");
	gtk_text_view_set_editable(GTK_TEXT_VIEW(gui->log_view), FALSE);
	gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(gui->log_view), FALSE);
	gtk_text_view_set_left_margin(GTK_TEXT_VIEW(gui->log_view), 12);
	gtk_text_view_set_right_margin(GTK_TEXT_VIEW(gui->log_view), 12);
	gtk_text_view_set_top_margin(GTK_TEXT_VIEW(gui->log_view), 10);
	gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(gui->log_view), 10);
	gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(gui->log_view), GTK_WRAP_WORD_CHAR);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), gui->log_view);
	gui->log_buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(gui->log_view));
	append_log_message(gui, "Ready. Enter a server IP and port to connect.");

	GtkWidget *side_panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
	gtk_widget_set_size_request(side_panel, 270, -1);
	gtk_box_append(GTK_BOX(content), side_panel);

	GtkWidget *connection_panel = create_panel("CONNECTION");
	gtk_box_append(GTK_BOX(side_panel), connection_panel);
	gui->ip_entry = gtk_entry_new();
	gtk_widget_add_css_class(gui->ip_entry, "sencd-entry");
	gtk_entry_set_placeholder_text(GTK_ENTRY(gui->ip_entry),
			"Server IP (default: 127.0.0.1)");
	gtk_box_append(GTK_BOX(connection_panel), gui->ip_entry);

	gui->port_entry = gtk_entry_new();
	gtk_widget_add_css_class(gui->port_entry, "sencd-entry");
	gtk_entry_set_placeholder_text(GTK_ENTRY(gui->port_entry), "Port (default: 8080)");
	gtk_box_append(GTK_BOX(connection_panel), gui->port_entry);

	GtkWidget *status_panel = create_panel("STATUS");
	gtk_box_append(GTK_BOX(side_panel), status_panel);
	gui->status_label = gtk_label_new("DISCONNECTED");
	gtk_widget_add_css_class(gui->status_label, "status-label");
	gtk_widget_add_css_class(gui->status_label, "status-disconnected");
	gtk_label_set_xalign(GTK_LABEL(gui->status_label), 0.0f);
	gtk_box_append(GTK_BOX(status_panel), gui->status_label);

	GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	gtk_box_append(GTK_BOX(page), actions);

	GtkWidget *clear_button = gtk_button_new_with_label("Clear log");
	gtk_widget_add_css_class(clear_button, "secondary-button");
	g_signal_connect(clear_button, "clicked", G_CALLBACK(clear_log_clicked), gui->log_buffer);
	gtk_box_append(GTK_BOX(actions), clear_button);

	gui->button = gtk_button_new_with_label("Connect");
	gtk_widget_add_css_class(gui->button, "connect-button");
	gtk_widget_set_hexpand(gui->button, TRUE);
	g_signal_connect(gui->button, "clicked", G_CALLBACK(connect_clicked), gui);
	gtk_box_append(GTK_BOX(actions), gui->button);

	log_set_sink(gui_log_sink, gui);
	gtk_window_present(GTK_WINDOW(gui->window));
}

int main(int argc, char *argv[]) {
	if (platform_socket_init() != 0) {
		g_printerr("sencd-client-gui: Failed to initialize networking\n");
		return 1;
	}

	configure_runtime_paths();
	gtk_init();
	configure_icon_theme();
	GtkSettings *settings = gtk_settings_get_default();
	if (settings != NULL) {
#if GTK_CHECK_VERSION(4, 20, 0)
		g_object_set(settings, "gtk-interface-color-scheme",
				GTK_INTERFACE_COLOR_SCHEME_DARK, NULL);
#else
		if (g_object_class_find_property(G_OBJECT_GET_CLASS(settings),
					"gtk-application-prefer-dark-theme") != NULL)
			g_object_set(settings, "gtk-application-prefer-dark-theme", TRUE, NULL);
#endif
	}
	install_css();

	GtkApplication *application = gtk_application_new(
		"io.github.g0ofycat.sencd", G_APPLICATION_DEFAULT_FLAGS);
	g_signal_connect(application, "activate", G_CALLBACK(activate), NULL);
	int status = g_application_run(G_APPLICATION(application), argc, argv);

	log_set_sink(NULL, NULL);
	client_controller_cleanup();
	g_object_unref(application);
	platform_socket_cleanup();
	g_free(gui_executable_dir);
	return status;
}
