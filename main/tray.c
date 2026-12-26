#include "tray.h"

#include <gio/gio.h>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include <string.h>

#define SENCD_TRAY_MESSAGE (WM_APP + 1)
#define SENCD_TRAY_OPEN 1001
#define SENCD_TRAY_STOP 1002

typedef struct {
	HWND window;
	NOTIFYICONDATAW icon;
	SENCD_TRAY_CALLBACK open_callback;
	SENCD_TRAY_CALLBACK stop_callback;
	gpointer user_data;
	guint dispatch_source;
} TRAY_STATE_T;

static TRAY_STATE_T tray;

static void show_tray_menu(HWND window) {
	HMENU menu = CreatePopupMenu();
	if (menu == NULL)
		return;

	AppendMenuW(menu, MF_STRING, SENCD_TRAY_OPEN, L"Open");
	AppendMenuW(menu, MF_STRING, SENCD_TRAY_STOP, L"Stop connection");
	POINT point;
	GetCursorPos(&point);
	SetForegroundWindow(window);
	UINT selected = TrackPopupMenu(menu,
			TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
			point.x, point.y, 0, window, NULL);
	DestroyMenu(menu);

	if (selected == SENCD_TRAY_OPEN && tray.open_callback != NULL)
		tray.open_callback(tray.user_data);
	else if (selected == SENCD_TRAY_STOP && tray.stop_callback != NULL)
		tray.stop_callback(tray.user_data);
}

static LRESULT CALLBACK tray_window_proc(HWND window, UINT message,
		WPARAM wparam, LPARAM lparam) {
	if (message == SENCD_TRAY_MESSAGE) {
		switch (LOWORD(lparam)) {
		case WM_LBUTTONUP:
		case WM_LBUTTONDBLCLK:
		case NIN_SELECT:
			if (tray.open_callback != NULL)
				tray.open_callback(tray.user_data);
			return 0;
		case WM_RBUTTONUP:
		case WM_CONTEXTMENU:
			show_tray_menu(window);
			return 0;
		default:
			break;
		}
	}

	return DefWindowProcW(window, message, wparam, lparam);
}

static gboolean dispatch_tray_messages(gpointer data) {
	(void)data;
	MSG message;
	while (tray.window != NULL &&
			PeekMessageW(&message, tray.window, 0, 0, PM_REMOVE)) {
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
	return G_SOURCE_CONTINUE;
}

gboolean sencd_tray_start(GtkWindow *window, const char *icon_path,
		SENCD_TRAY_CALLBACK open_callback, SENCD_TRAY_CALLBACK stop_callback,
		gpointer user_data, GError **error) {
	(void)icon_path;
	if (tray.window != NULL)
		return TRUE;

	(void)window;
	tray.open_callback = open_callback;
	tray.stop_callback = stop_callback;
	tray.user_data = user_data;

	HINSTANCE instance = GetModuleHandleW(NULL);
	WNDCLASSW window_class = {0};
	window_class.lpfnWndProc = tray_window_proc;
	window_class.hInstance = instance;
	window_class.lpszClassName = L"sencd-tray-window";
	if (RegisterClassW(&window_class) == 0 &&
			GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
				"Could not register the Windows tray window (error %lu)",
				(unsigned long)GetLastError());
		return FALSE;
	}

	tray.window = CreateWindowExW(WS_EX_TOOLWINDOW, window_class.lpszClassName,
			L"sencd", WS_OVERLAPPED, 0, 0, 0, 0, NULL, NULL, instance, NULL);
	if (tray.window == NULL) {
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
				"Could not create the Windows tray window (error %lu)",
				(unsigned long)GetLastError());
		return FALSE;
	}

	HICON icon_handle = (HICON)LoadImageW(instance, L"sencd_client_icon",
			IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR | LR_SHARED);
	if (icon_handle == NULL) {
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
				"Could not load the embedded tray icon (error %lu)",
				(unsigned long)GetLastError());
		DestroyWindow(tray.window);
		tray.window = NULL;
		return FALSE;
	}

	tray.icon.cbSize = sizeof(tray.icon);
	tray.icon.hWnd = tray.window;
	tray.icon.uID = 1;
	tray.icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
	tray.icon.uCallbackMessage = SENCD_TRAY_MESSAGE;
	tray.icon.hIcon = icon_handle;
	lstrcpynW(tray.icon.szTip, L"sencd - connected",
			(int)G_N_ELEMENTS(tray.icon.szTip));
	if (!Shell_NotifyIconW(NIM_ADD, &tray.icon)) {
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
				"Could not add the Windows notification-area icon");
		DestroyWindow(tray.window);
		tray.window = NULL;
		return FALSE;
	}

	tray.icon.uVersion = NOTIFYICON_VERSION_4;
	Shell_NotifyIconW(NIM_SETVERSION, &tray.icon);
	tray.dispatch_source = g_timeout_add(50, dispatch_tray_messages, NULL);
	return TRUE;
}

void sencd_tray_stop(void) {
	if (tray.dispatch_source != 0)
		g_source_remove(tray.dispatch_source);
	tray.dispatch_source = 0;
	if (tray.window != NULL) {
		Shell_NotifyIconW(NIM_DELETE, &tray.icon);
		DestroyWindow(tray.window);
	}
	tray.window = NULL;
	memset(&tray.icon, 0, sizeof(tray.icon));
	tray.open_callback = NULL;
	tray.stop_callback = NULL;
	tray.user_data = NULL;
}

#else
static const char *TRAY_ITEM_PATH = "/io/github/g0ofycat/sencd/StatusNotifierItem";
static const char *TRAY_MENU_PATH = "/io/github/g0ofycat/sencd/Menu";

typedef struct {
	GDBusConnection *connection;
	SENCD_TRAY_CALLBACK open_callback;
	SENCD_TRAY_CALLBACK stop_callback;
	gpointer user_data;
	guint item_registration;
	guint menu_registration;
	GVariant *icon_pixmaps;
} TRAY_STATE_T;

static TRAY_STATE_T tray;

static const char *TRAY_XML =
	"<node>"
	" <interface name='org.kde.StatusNotifierItem'>"
	"  <method name='Activate'><arg type='i' direction='in'/><arg type='i' direction='in'/></method>"
	"  <method name='SecondaryActivate'><arg type='i' direction='in'/><arg type='i' direction='in'/></method>"
	"  <method name='ContextMenu'><arg type='i' direction='in'/><arg type='i' direction='in'/></method>"
	"  <method name='Scroll'><arg type='i' direction='in'/><arg type='s' direction='in'/></method>"
	"  <property name='Category' type='s' access='read'/>"
	"  <property name='Id' type='s' access='read'/>"
	"  <property name='Title' type='s' access='read'/>"
	"  <property name='Status' type='s' access='read'/>"
	"  <property name='WindowId' type='u' access='read'/>"
	"  <property name='IconName' type='s' access='read'/>"
	"  <property name='IconPixmap' type='a(iiay)' access='read'/>"
	"  <property name='OverlayIconName' type='s' access='read'/>"
	"  <property name='OverlayIconPixmap' type='a(iiay)' access='read'/>"
	"  <property name='AttentionIconName' type='s' access='read'/>"
	"  <property name='AttentionIconPixmap' type='a(iiay)' access='read'/>"
	"  <property name='AttentionMovieName' type='s' access='read'/>"
	"  <property name='ToolTip' type='(sa(iiay)ss)' access='read'/>"
	"  <property name='ItemIsMenu' type='b' access='read'/>"
	"  <property name='Menu' type='o' access='read'/>"
	" </interface>"
	" <interface name='com.canonical.dbusmenu'>"
	"  <method name='GetLayout'><arg type='i' direction='in'/><arg type='i' direction='in'/>"
	"   <arg type='as' direction='in'/><arg type='u' direction='out'/>"
	"   <arg type='(ia{sv}av)' direction='out'/></method>"
	"  <method name='GetGroupProperties'><arg type='ai' direction='in'/><arg type='as' direction='in'/>"
	"   <arg type='a(ia{sv})' direction='out'/></method>"
	"  <method name='GetProperty'><arg type='i' direction='in'/><arg type='s' direction='in'/>"
	"   <arg type='v' direction='out'/></method>"
	"  <method name='Event'><arg type='i' direction='in'/><arg type='s' direction='in'/>"
	"   <arg type='v' direction='in'/><arg type='u' direction='in'/></method>"
	"  <method name='EventGroup'><arg type='a(isvu)' direction='in'/><arg type='ai' direction='out'/></method>"
	"  <method name='AboutToShow'><arg type='i' direction='in'/><arg type='b' direction='out'/></method>"
	"  <method name='AboutToShowGroup'><arg type='ai' direction='in'/>"
	"   <arg type='ai' direction='out'/><arg type='ai' direction='out'/></method>"
	"  <property name='Version' type='u' access='read'/>"
	"  <property name='TextDirection' type='s' access='read'/>"
	"  <property name='Status' type='s' access='read'/>"
	"  <property name='IconThemePath' type='as' access='read'/>"
	"  <signal name='LayoutUpdated'><arg type='u'/><arg type='i'/></signal>"
	"  <signal name='ItemsPropertiesUpdated'><arg type='a(ia{sv})'/><arg type='a(ias)'/></signal>"
	" </interface>"
	"</node>";

static GVariant *empty_pixmaps(void) {
	GVariantBuilder builder;
	g_variant_builder_init(&builder, G_VARIANT_TYPE("a(iiay)"));
	return g_variant_builder_end(&builder);
}

static GVariant *load_icon_pixmaps(const char *icon_path, GError **error) {
	GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file_at_scale(icon_path, 64, 64,
			TRUE, error);
	if (pixbuf == NULL)
		return NULL;

	int width = gdk_pixbuf_get_width(pixbuf);
	int height = gdk_pixbuf_get_height(pixbuf);
	int rowstride = gdk_pixbuf_get_rowstride(pixbuf);
	int channels = gdk_pixbuf_get_n_channels(pixbuf);
	guchar *pixels = gdk_pixbuf_get_pixels(pixbuf);
	gsize byte_count = (gsize)width * (gsize)height * 4;
	guchar *argb = g_malloc(byte_count);
	for (int y = 0; y < height; y++) {
		for (int x = 0; x < width; x++) {
			const guchar *source = pixels + y * rowstride + x * channels;
			guchar *target = argb + ((gsize)y * width + x) * 4;
			target[0] = channels == 4 ? source[3] : 255;
			target[1] = source[0];
			target[2] = source[1];
			target[3] = source[2];
		}
	}

	GVariantBuilder pixmaps;
	g_variant_builder_init(&pixmaps, G_VARIANT_TYPE("a(iiay)"));
	g_variant_builder_add(&pixmaps, "(ii@ay)", width, height,
			g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, argb, byte_count, 1));
	GVariant *result = g_variant_builder_end(&pixmaps);
	g_free(argb);
	g_object_unref(pixbuf);
	return result;
}

static GVariant *menu_item(int id, const char *label) {
	GVariantBuilder properties;
	g_variant_builder_init(&properties, G_VARIANT_TYPE("a{sv}"));
	g_variant_builder_add(&properties, "{sv}", "label", g_variant_new_string(label));
	g_variant_builder_add(&properties, "{sv}", "enabled", g_variant_new_boolean(TRUE));
	g_variant_builder_add(&properties, "{sv}", "visible", g_variant_new_boolean(TRUE));

	GVariantBuilder children;
	g_variant_builder_init(&children, G_VARIANT_TYPE("av"));
	return g_variant_new("(i@a{sv}@av)", id,
			g_variant_builder_end(&properties),
			g_variant_builder_end(&children));
}

static GVariant *menu_layout(void) {
	GVariantBuilder properties;
	GVariantBuilder children;
	g_variant_builder_init(&properties, G_VARIANT_TYPE("a{sv}"));
	g_variant_builder_init(&children, G_VARIANT_TYPE("av"));
	g_variant_builder_add(&children, "v", menu_item(1, "Open"));
	g_variant_builder_add(&children, "v", menu_item(2, "Stop connection"));
	return g_variant_new("(i@a{sv}@av)", 0,
			g_variant_builder_end(&properties),
			g_variant_builder_end(&children));
}

static void tray_method_call(GDBusConnection *connection, const gchar *sender,
		const gchar *object_path, const gchar *interface_name,
		const gchar *method_name, GVariant *parameters,
		GDBusMethodInvocation *invocation, gpointer user_data) {
	(void)connection;
	(void)sender;
	(void)object_path;
	(void)user_data;

	if (g_str_equal(interface_name, "org.kde.StatusNotifierItem")) {
		if (g_str_equal(method_name, "Activate") ||
				g_str_equal(method_name, "SecondaryActivate")) {
			if (tray.open_callback != NULL)
				tray.open_callback(tray.user_data);
		}
		g_dbus_method_invocation_return_value(invocation, NULL);
		return;
	}

	if (g_str_equal(method_name, "GetLayout")) {
		g_dbus_method_invocation_return_value(invocation,
				g_variant_new("(u@(ia{sv}av))", 1, menu_layout()));
	} else if (g_str_equal(method_name, "GetGroupProperties")) {
		GVariantBuilder result;
		g_variant_builder_init(&result, G_VARIANT_TYPE("a(ia{sv})"));
		g_dbus_method_invocation_return_value(invocation,
				g_variant_new("(a(ia{sv}))", &result));
	} else if (g_str_equal(method_name, "GetProperty")) {
		gint32 id;
		const gchar *property;
		g_variant_get(parameters, "(i&s)", &id, &property);
		if ((id == 1 || id == 2) && g_str_equal(property, "label"))
			g_dbus_method_invocation_return_value(invocation,
					g_variant_new("(v)", g_variant_new_string(
						id == 1 ? "Open" : "Stop connection")));
		else if ((id == 1 || id == 2) &&
				(g_str_equal(property, "enabled") || g_str_equal(property, "visible")))
			g_dbus_method_invocation_return_value(invocation,
					g_variant_new("(v)", g_variant_new_boolean(TRUE)));
		else
			g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR,
					G_DBUS_ERROR_INVALID_ARGS, "Unknown menu property");
	} else if (g_str_equal(method_name, "Event")) {
		gint32 id;
		const gchar *event;
		GVariant *value;
		guint32 timestamp;
		g_variant_get(parameters, "(i&svu)", &id, &event, &value, &timestamp);
		(void)timestamp;
		if (g_str_equal(event, "clicked")) {
			if (id == 1 && tray.open_callback != NULL)
				tray.open_callback(tray.user_data);
			else if (id == 2 && tray.stop_callback != NULL)
				tray.stop_callback(tray.user_data);
		}
		g_variant_unref(value);
		g_dbus_method_invocation_return_value(invocation, NULL);
	} else if (g_str_equal(method_name, "EventGroup")) {
		GVariantBuilder result;
		g_variant_builder_init(&result, G_VARIANT_TYPE("ai"));
		g_dbus_method_invocation_return_value(invocation,
				g_variant_new("(ai)", &result));
	} else if (g_str_equal(method_name, "AboutToShow")) {
		g_dbus_method_invocation_return_value(invocation, g_variant_new("(b)", FALSE));
	} else if (g_str_equal(method_name, "AboutToShowGroup")) {
		GVariantBuilder updated;
		GVariantBuilder errors;
		g_variant_builder_init(&updated, G_VARIANT_TYPE("ai"));
		g_variant_builder_init(&errors, G_VARIANT_TYPE("ai"));
		g_dbus_method_invocation_return_value(invocation,
				g_variant_new("(ai@ai)", &updated,
					g_variant_builder_end(&errors)));
	} else {
		g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR,
				G_DBUS_ERROR_UNKNOWN_METHOD, "Unknown tray menu method");
	}
}

static GVariant *tray_get_property(GDBusConnection *connection,
		const gchar *sender, const gchar *object_path,
		const gchar *interface_name, const gchar *property_name,
		GError **error, gpointer user_data) {
	(void)connection;
	(void)sender;
	(void)object_path;
	(void)user_data;

	if (g_str_equal(interface_name, "org.kde.StatusNotifierItem")) {
		if (g_str_equal(property_name, "Category")) return g_variant_new_string("ApplicationStatus");
		if (g_str_equal(property_name, "Id")) return g_variant_new_string("sencd");
		if (g_str_equal(property_name, "Title")) return g_variant_new_string("sencd");
		if (g_str_equal(property_name, "Status")) return g_variant_new_string("Active");
		if (g_str_equal(property_name, "WindowId")) return g_variant_new_uint32(0);
		if (g_str_equal(property_name, "IconName")) return g_variant_new_string("sencd");
		if (g_str_equal(property_name, "IconPixmap"))
			return g_variant_ref(tray.icon_pixmaps);
		if (g_str_equal(property_name, "OverlayIconPixmap") ||
				g_str_equal(property_name, "AttentionIconPixmap"))
			return empty_pixmaps();
		if (g_str_equal(property_name, "OverlayIconName") ||
				g_str_equal(property_name, "AttentionIconName") ||
				g_str_equal(property_name, "AttentionMovieName"))
			return g_variant_new_string("");
		if (g_str_equal(property_name, "ToolTip")) {
			GVariantBuilder icons;
			g_variant_builder_init(&icons, G_VARIANT_TYPE("a(iiay)"));
			return g_variant_new("(s@a(iiay)ss)", "sencd",
					g_variant_builder_end(&icons), "Connected", "Right-click for actions");
		}
		if (g_str_equal(property_name, "ItemIsMenu")) return g_variant_new_boolean(FALSE);
		if (g_str_equal(property_name, "Menu")) return g_variant_new_object_path(TRAY_MENU_PATH);
	} else if (g_str_equal(interface_name, "com.canonical.dbusmenu")) {
		if (g_str_equal(property_name, "Version")) return g_variant_new_uint32(3);
		if (g_str_equal(property_name, "TextDirection")) return g_variant_new_string("ltr");
		if (g_str_equal(property_name, "Status")) return g_variant_new_string("normal");
		if (g_str_equal(property_name, "IconThemePath")) {
			GVariantBuilder paths;
			g_variant_builder_init(&paths, G_VARIANT_TYPE("as"));
			return g_variant_builder_end(&paths);
		}
	}

	g_set_error(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_PROPERTY,
			"Unknown tray property %s", property_name);
	return NULL;
}

static const GDBusInterfaceVTable tray_vtable = {
	.method_call = tray_method_call,
	.get_property = tray_get_property
};

gboolean sencd_tray_start(GtkWindow *window, const char *icon_path,
		SENCD_TRAY_CALLBACK open_callback, SENCD_TRAY_CALLBACK stop_callback,
		gpointer user_data, GError **error) {
	(void)window;
	if (tray.connection != NULL)
		return TRUE;

	tray.icon_pixmaps = load_icon_pixmaps(icon_path, error);
	if (tray.icon_pixmaps == NULL)
		return FALSE;
	GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(TRAY_XML, error);
	if (node == NULL) {
		g_variant_unref(tray.icon_pixmaps);
		tray.icon_pixmaps = NULL;
		return FALSE;
	}

	tray.connection = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, error);
	if (tray.connection == NULL) {
		g_dbus_node_info_unref(node);
		g_variant_unref(tray.icon_pixmaps);
		tray.icon_pixmaps = NULL;
		return FALSE;
	}
	tray.open_callback = open_callback;
	tray.stop_callback = stop_callback;
	tray.user_data = user_data;

	tray.item_registration = g_dbus_connection_register_object(
			tray.connection, TRAY_ITEM_PATH,
			g_dbus_node_info_lookup_interface(node, "org.kde.StatusNotifierItem"),
			&tray_vtable, NULL, NULL, error);
	tray.menu_registration = g_dbus_connection_register_object(
			tray.connection, TRAY_MENU_PATH,
			g_dbus_node_info_lookup_interface(node, "com.canonical.dbusmenu"),
			&tray_vtable, NULL, NULL, error);
	g_dbus_node_info_unref(node);
	if (tray.item_registration == 0 || tray.menu_registration == 0) {
		sencd_tray_stop();
		return FALSE;
	}

	GVariant *reply = g_dbus_connection_call_sync(tray.connection,
			"org.kde.StatusNotifierWatcher",
			"/StatusNotifierWatcher",
			"org.kde.StatusNotifierWatcher",
			"RegisterStatusNotifierItem",
			g_variant_new("(s)", TRAY_ITEM_PATH),
			NULL, G_DBUS_CALL_FLAGS_NONE, 3000, NULL, error);
	if (reply == NULL) {
		sencd_tray_stop();
		if (error != NULL && *error != NULL) {
			GError *cause = *error;
			*error = g_error_new(G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
					"No Linux system-tray host is available: %s", cause->message);
			g_error_free(cause);
		}
		return FALSE;
	}
	g_variant_unref(reply);
	g_dbus_connection_flush_sync(tray.connection, NULL, NULL);
	return TRUE;
}

void sencd_tray_stop(void) {
	if (tray.connection != NULL) {
		if (tray.item_registration != 0)
			g_dbus_connection_unregister_object(tray.connection, tray.item_registration);
		if (tray.menu_registration != 0)
			g_dbus_connection_unregister_object(tray.connection, tray.menu_registration);
		g_object_unref(tray.connection);
	}
	if (tray.icon_pixmaps != NULL)
		g_variant_unref(tray.icon_pixmaps);
	memset(&tray, 0, sizeof(tray));
}
#endif
