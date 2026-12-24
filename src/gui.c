#include <gtk/gtk.h>
#include <signal.h>
#include <locale.h>
#include "client/client_app.h"

typedef GtkWidget Widget;
typedef enum {
    PING, REGISTER, LOGIN, LOGOUT, PASSWORD, LIST, ADD, RENAME, REMOVE,
    INFO, POWER_ON, POWER_OFF, CONTROL, ROUTE, INSERT, EDIT, DROP,
    LATEST, HISTORY, MORE
} Action;

typedef struct {
    Action action;
    char *id, *first, *second, *third;
    double x, y;
    unsigned position;
    uint64_t cursor;
} Request;

static struct client_app app;
static struct {
    Widget *window, *stack, *login, *panel, *tabs, *status, *user, *password;
    Widget *devices, *id, *name, *detail, *speed, *altitude, *account;
    Widget *position, *lat, *lon, *route, *current, *replacement, *confirm;
    Widget *metrics[6], *stamp, *history, *more, *live;
    gboolean busy, closing, prompting;
    gulong selection_handler;
    uint64_t cursor;
    char preferred[PROTO_DEVICE_ID_MAX];
} ui;

static void run(Action action);
static void label(Widget *w, const char *s)
{
    g_autofree char *valid = g_utf8_make_valid(s, -1);
    gtk_label_set_text(GTK_LABEL(w), valid);
}

static const char *entry(Widget *w) { return gtk_entry_get_text(GTK_ENTRY(w)); }
static void clear(Widget *w) { gtk_entry_set_text(GTK_ENTRY(w), ""); }
static const char *selected(void) { return gtk_combo_box_get_active_id(GTK_COMBO_BOX(ui.devices)); }

static void reset_view(void)
{
    label(ui.detail, "Chọn thiết bị và bấm Chi tiết để xem trạng thái.");
    label(ui.stamp, "Chưa tải dữ liệu");
    for (int i = 0; i < 6; i++) label(ui.metrics[i], "—");
    label(ui.history, "");
    label(ui.route, "");
    gtk_widget_set_sensitive(ui.more, FALSE);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.live), FALSE);
    ui.cursor = 0;
    clear(ui.name);
    Widget *fields[] = {ui.speed, ui.altitude, ui.lat, ui.lon, ui.position};
    for (unsigned i = 0; i < G_N_ELEMENTS(fields); i++)
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(fields[i]), i == 4 ? 1 : 0);
}

static void populate(const char *preferred)
{
    GtkComboBox *combo = GTK_COMBO_BOX(ui.devices);
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(combo));
    for (size_t i = 0; i < app.device_count; i++) {
        struct client_device_summary *d = &app.devices[i];
        g_autofree char *title = g_strdup_printf("%s  ·  %s  ·  %s", d->id, d->name, d->state);
        g_autofree char *valid = g_utf8_make_valid(title, -1);
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), d->id, valid);
    }
    if (!gtk_combo_box_set_active_id(combo, preferred) && app.device_count)
        gtk_combo_box_set_active(combo, 0);
}

static void show_report(void)
{
    struct proto_telemetry *t = &app.latest_report;
    if (!app.has_latest_report) {
        label(ui.stamp, "Thiết bị chưa có báo cáo");
        for (int i = 0; i < 6; i++) label(ui.metrics[i], "—");
        return;
    }
    g_autoptr(GDateTime) date = g_date_time_new_from_unix_utc(t->measured_at);
    g_autofree char *time = date ? g_date_time_format(date, "%d/%m/%Y  %T UTC") : g_strdup("—");
    g_autofree char *stamp = g_strdup_printf("%s   ·   %s   ·   GPS %.6f, %.6f",
                                            time, t->operating_state, t->latitude, t->longitude);
    label(ui.stamp, stamp);
    char data[6][80];
    g_snprintf(data[0], 80, "%.1f °C", t->temperature_c);
    g_snprintf(data[1], 80, "%.0f %%", t->humidity_pct);
    g_snprintf(data[2], 80, "%d", t->air_quality_index);
    g_snprintf(data[3], 80, "%.1f m/s", t->speed_m_s);
    g_snprintf(data[4], 80, "%.1f m", t->altitude_m);
    g_snprintf(data[5], 80, "%.0f %%  ·  %.0f m", t->battery_pct, t->remaining_range_m);
    for (int i = 0; i < 6; i++) label(ui.metrics[i], data[i]);
}

static void show_rows(gboolean route)
{
    GString *rows = g_string_new(NULL);
    if (route) {
        for (size_t i = 0; i < app.waypoint_count; i++) {
            struct client_waypoint *w = &app.waypoints[i];
            g_string_append_printf(rows, "Chặng %u      %.6f,  %.6f\n", w->position,
                                   w->latitude, w->longitude);
        }
    } else {
        for (size_t i = 0; i < app.history_count; i++) {
            char line[512];
            client_app_format_report(&app.history[i], line, sizeof line);
            g_string_append_printf(rows, "%s\n\n", line);
        }
        ui.cursor = app.report_cursor;
        gtk_widget_set_sensitive(ui.more, ui.cursor != 0);
    }
    label(route ? ui.route : ui.history, rows->len ? rows->str : "Chưa có dữ liệu");
    g_string_free(rows, TRUE);
}

/* Only one worker can own the TCP connection. No GTK access on this thread. */
static bool execute(Request *r)
{
    const char *id = r->id;
    switch (r->action) {
    case PING: return client_app_ping(&app);
    case REGISTER: return client_app_register(&app, r->first, r->second);
    case LOGIN: return client_app_login(&app, r->first, r->second);
    case LOGOUT: return client_app_logout(&app);
    case PASSWORD: return client_app_change_password(&app, r->first, r->second, r->third);
    case LIST: return client_app_list_devices(&app);
    case ADD: return client_app_add_device(&app, id, r->first);
    case RENAME: return client_app_update_device(&app, id, r->first);
    case REMOVE: return client_app_delete_device(&app, id);
    case INFO: return client_app_get_device(&app, id);
    case POWER_ON: case POWER_OFF: return client_app_set_power(&app, id, r->action == POWER_ON);
    case CONTROL: return client_app_set_controls(&app, id, r->x, r->y);
    case ROUTE: return client_app_list_waypoints(&app, id);
    case INSERT: return client_app_add_waypoint(&app, id, r->position, r->x, r->y);
    case EDIT: return client_app_update_waypoint(&app, id, r->position, r->x, r->y);
    case DROP: return client_app_delete_waypoint(&app, id, r->position);
    case LATEST: return client_app_fetch_latest_report(&app, id);
    case HISTORY: case MORE: return client_app_fetch_report_history(&app, id, r->cursor);
    }
    return false;
}

static void worker(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    (void)cancel;
    g_task_return_boolean(task, execute(data));
}

static void release(gpointer data)
{
    Request *r = data;
    g_free(r->id);
    g_free(r->first);
    g_free(r->second);
    g_free(r->third);
    g_free(r);
}

static void finished(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    Request *r = data;
    gboolean ok = g_task_propagate_boolean(G_TASK(result), NULL);
    ui.busy = FALSE;
    if (ui.closing) {
        gtk_main_quit();
        return;
    }
    gtk_widget_set_sensitive(ui.stack, TRUE);
    label(ui.status, app.last_message);
    if (!app.logged_in) {
        gtk_stack_set_visible_child(GTK_STACK(ui.stack), ui.login);
        gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(ui.devices));
        clear(ui.current);
        clear(ui.replacement);
        clear(ui.confirm);
        clear(ui.id);
        reset_view();
        return;
    }
    if (!ok) {
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.live), FALSE);
        return;
    }
    switch (r->action) {
    case LOGIN:
        label(ui.account, app.username);
        gtk_stack_set_visible_child(GTK_STACK(ui.stack), ui.panel);
        gtk_notebook_set_current_page(GTK_NOTEBOOK(ui.tabs), 0);
        run(LIST);
        break;
    case ADD: case REMOVE: case RENAME:
        clear(ui.id);
        gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(ui.devices));
        g_strlcpy(ui.preferred, r->action == REMOVE ? "" : r->id, sizeof ui.preferred);
        run(LIST);
        break;
    case LIST: populate(r->id); break;
    case INFO: {
        g_auto(GStrv) parts = g_strsplit(app.last_detail, "|", -1);
        size_t n = g_strv_length(parts);
        if (n >= 6) {
            g_autofree char *info = g_strdup_printf("%s   ·   %s   ·   %s   ·   %s m/s   ·   %s m",
                r->id, parts[n-4], parts[n-3], parts[n-2], parts[n-1]);
            GtkComboBox *combo = GTK_COMBO_BOX(ui.devices);
            GtkTreeIter iter;
            int index = gtk_combo_box_get_active(combo);
            if (index >= 0 && (size_t)index < app.device_count &&
                gtk_combo_box_get_active_iter(combo, &iter)) {
                struct client_device_summary *d = &app.devices[index];
                g_strlcpy(d->state, parts[n-4], sizeof d->state);
                g_autofree char *title = g_strdup_printf("%s  ·  %s  ·  %s", d->id, d->name, d->state);
                g_autofree char *valid = g_utf8_make_valid(title, -1);
                g_signal_handler_block(combo, ui.selection_handler);
                gtk_list_store_set(GTK_LIST_STORE(gtk_combo_box_get_model(combo)), &iter, 0, valid, -1);
                g_signal_handler_unblock(combo, ui.selection_handler);
            }
            label(ui.detail, info);
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.speed), g_ascii_strtod(parts[n-2], NULL));
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.altitude), g_ascii_strtod(parts[n-1], NULL));
            label(ui.status, "Đã tải thông tin thiết bị.");
        }
        break;
    }
    case POWER_ON: case POWER_OFF: case CONTROL: run(INFO); break;
    case INSERT: case EDIT: case DROP: run(ROUTE); break;
    case ROUTE: show_rows(TRUE); break;
    case LATEST: show_report(); break;
    case HISTORY: case MORE: show_rows(FALSE); break;
    default: break;
    }
}

static gboolean confirm_delete(Action action, const char *id, unsigned position)
{
    ui.prompting = TRUE;
    g_autofree char *question = action == REMOVE
        ? g_strdup_printf("Xóa thiết bị %s và dữ liệu liên quan?", id)
        : g_strdup_printf("Xóa chặng %u của %s?", position, id);
    Widget *dialog = gtk_message_dialog_new(GTK_WINDOW(ui.window), GTK_DIALOG_MODAL,
        GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE, "%s", question);
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), "Hủy", GTK_RESPONSE_CANCEL,
                           "Xóa", GTK_RESPONSE_ACCEPT, NULL);
    int result = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    ui.prompting = FALSE;
    return result == GTK_RESPONSE_ACCEPT;
}

static double number(Widget *w)
{
    gtk_spin_button_update(GTK_SPIN_BUTTON(w));
    return gtk_spin_button_get_value(GTK_SPIN_BUTTON(w));
}

static void run(Action action)
{
    if (ui.busy || ui.closing || ui.prompting) return;
    const char *id = action == ADD ? entry(ui.id) : selected();
    if (action >= ADD && (!id || !*id)) {
        label(ui.status, action == ADD ? "Nhập mã thiết bị mới." : "Hãy chọn thiết bị trước.");
        return;
    }
    if ((action == LOGIN || action == REGISTER) && (!*entry(ui.user) || !*entry(ui.password))) {
        label(ui.status, "Vui lòng nhập tên đăng nhập và mật khẩu.");
        return;
    }
    if ((action == ADD || action == RENAME) && !*entry(ui.name)) {
        label(ui.status, "Vui lòng nhập tên thiết bị.");
        return;
    }
    unsigned pos = (unsigned)number(ui.position);
    if ((action == REMOVE || action == DROP) && !confirm_delete(action, id, pos)) return;

    Request *r = g_new0(Request, 1);
    r->action = action;
    r->id = g_strdup(action == LIST && *ui.preferred ? ui.preferred : (id ? id : ""));
    ui.preferred[0] = 0;
    r->position = pos;
    if (action == LOGIN || action == REGISTER) {
        r->first = g_strdup(entry(ui.user));
        r->second = g_strdup(entry(ui.password));
        clear(ui.password);
    } else if (action == PASSWORD) {
        r->first = g_strdup(entry(ui.current));
        r->second = g_strdup(entry(ui.replacement));
        r->third = g_strdup(entry(ui.confirm));
        clear(ui.current);
        clear(ui.replacement);
        clear(ui.confirm);
    } else if (action == ADD || action == RENAME) {
        r->first = g_strdup(entry(ui.name));
    } else if (action == CONTROL) {
        r->x = number(ui.speed);
        r->y = number(ui.altitude);
    } else if (action == INSERT || action == EDIT) {
        r->x = number(ui.lat);
        r->y = number(ui.lon);
    } else if (action == MORE) {
        r->cursor = ui.cursor;
    }
    ui.busy = TRUE;
    gtk_widget_set_sensitive(ui.stack, FALSE);
    label(ui.status, "Đang kết nối với máy chủ…");
    GTask *task = g_task_new(NULL, NULL, finished, r);
    g_task_set_task_data(task, r, release);
    g_task_run_in_thread(task, worker);
    g_object_unref(task);
}

static gboolean refresh(gpointer data)
{
    (void)data;
    if (ui.closing) return G_SOURCE_REMOVE;
    if (!ui.busy && selected() && gtk_notebook_get_current_page(GTK_NOTEBOOK(ui.tabs)) == 2 &&
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.live))) run(LATEST);
    return G_SOURCE_CONTINUE;
}

static void clicked(Widget *w, gpointer data)
{
    (void)w;
    run(GPOINTER_TO_INT(data));
}

static Widget *pack(Widget *parent, Widget *child, gboolean expand)
{
    gtk_box_pack_start(GTK_BOX(parent), child, expand, TRUE, 0);
    return child;
}

static Widget *row(Widget *parent)
{
    return pack(parent, gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10), FALSE);
}

static Widget *text(Widget *parent, const char *value, const char *style)
{
    Widget *w = pack(parent, gtk_label_new(value), FALSE);
    gtk_label_set_xalign(GTK_LABEL(w), 0);
    if (style) gtk_style_context_add_class(gtk_widget_get_style_context(w), style);
    return w;
}

static Widget *button(Widget *parent, const char *title, Action action)
{
    Widget *w = pack(parent, gtk_button_new_with_label(title), FALSE);
    if (action == LOGIN || action == CONTROL || action == INSERT || action == ADD)
        gtk_style_context_add_class(gtk_widget_get_style_context(w), "suggested-action");
    if (action == REMOVE || action == DROP)
        gtk_style_context_add_class(gtk_widget_get_style_context(w), "destructive-action");
    g_signal_connect(w, "clicked", G_CALLBACK(clicked), GINT_TO_POINTER(action));
    return w;
}

static Widget *field(Widget *parent, const char *title, gboolean secret)
{
    Widget *w = pack(parent, gtk_entry_new(), FALSE);
    gtk_entry_set_placeholder_text(GTK_ENTRY(w), title);
    gtk_entry_set_visibility(GTK_ENTRY(w), !secret);
    gtk_entry_set_max_length(GTK_ENTRY(w), 128);
    gtk_widget_set_tooltip_text(w, title);
    return w;
}

static Widget *spin(Widget *parent, const char *title, double min, double max, int digits)
{
    Widget *box = pack(parent, gtk_box_new(GTK_ORIENTATION_VERTICAL, 6), TRUE);
    text(box, title, NULL);
    Widget *w = pack(box, gtk_spin_button_new_with_range(min, max, digits ? 0.1 : 1), FALSE);
    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(w), digits);
    return w;
}

static Widget *page(const char *title)
{
    Widget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(box), 18);
    gtk_notebook_append_page(GTK_NOTEBOOK(ui.tabs), box, gtk_label_new(title));
    return box;
}

static Widget *results(Widget *parent)
{
    Widget *scroller = pack(parent, gtk_scrolled_window_new(NULL, NULL), TRUE);
    gtk_widget_set_size_request(scroller, -1, 145);
    Widget *w = gtk_label_new("");
    gtk_label_set_selectable(GTK_LABEL(w), TRUE);
    gtk_label_set_line_wrap(GTK_LABEL(w), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(w), 92);
    gtk_label_set_xalign(GTK_LABEL(w), 0);
    gtk_label_set_yalign(GTK_LABEL(w), 0);
    gtk_container_add(GTK_CONTAINER(scroller), w);
    return w;
}

static void build_pages(void)
{
    Widget *box = page("Thiết bị");
    text(box, "Quản lý thiết bị", "title");
    Widget *line = row(box);
    ui.id = field(line, "Mã khi thêm mới", FALSE);
    ui.name = field(line, "Tên thiết bị", FALSE);
    button(line, "Thêm", ADD);
    button(line, "Đổi tên đã chọn", RENAME);
    button(line, "Xóa đã chọn", REMOVE);
    gtk_box_pack_start(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 6);
    text(box, "Điều khiển từ xa", "title");
    ui.detail = text(box, "", NULL);
    line = row(box);
    button(line, "Chi tiết", INFO);
    button(line, "Bật", POWER_ON);
    button(line, "Tắt", POWER_OFF);
    line = row(box);
    ui.speed = spin(line, "Tốc độ (m/s)", 0, 30, 1);
    ui.altitude = spin(line, "Độ cao (m)", 0, 500, 1);
    button(row(box), "Áp dụng thông số", CONTROL);

    box = page("Lịch bay");
    text(box, "Các chặng theo thứ tự bay", "title");
    line = row(box);
    ui.position = spin(line, "Thứ tự", 1, G_MAXINT, 0);
    ui.lat = spin(line, "Vĩ độ", -90, 90, 6);
    ui.lon = spin(line, "Kinh độ", -180, 180, 6);
    line = row(box);
    button(line, "Tải lịch bay", ROUTE);
    button(line, "Thêm chặng", INSERT);
    button(line, "Sửa theo thứ tự", EDIT);
    button(line, "Xóa chặng", DROP);
    ui.route = results(box);

    box = page("Báo cáo");
    line = row(box);
    button(line, "Báo cáo mới nhất", LATEST);
    ui.live = pack(line, gtk_check_button_new_with_label("Cập nhật mỗi 2 giây"), FALSE);
    ui.stamp = text(box, "", NULL);
    const char *titles[] = {"Nhiệt độ", "Độ ẩm", "AQI", "Tốc độ", "Độ cao", "Pin / Tầm bay"};
    line = row(box);
    for (int i = 0; i < 6; i++) {
        Widget *tile = pack(line, gtk_box_new(GTK_ORIENTATION_VERTICAL, 5), TRUE);
        gtk_style_context_add_class(gtk_widget_get_style_context(tile), "tile");
        text(tile, titles[i], NULL);
        ui.metrics[i] = text(tile, "—", "metric");
    }
    line = row(box);
    button(line, "Tải lịch sử", HISTORY);
    ui.more = button(line, "Trang sau", MORE);
    ui.history = results(box);

    box = page("Tài khoản");
    text(box, "Đổi mật khẩu", "title");
    ui.current = field(box, "Mật khẩu hiện tại", TRUE);
    ui.replacement = field(box, "Mật khẩu mới", TRUE);
    ui.confirm = field(box, "Xác nhận mật khẩu mới", TRUE);
    button(row(box), "Lưu mật khẩu", PASSWORD);
}

static void close_window(Widget *window, gpointer data)
{
    (void)window;
    (void)data;
    ui.closing = TRUE;
    if (!ui.busy) gtk_main_quit();
}

static void changed(GtkComboBox *combo, gpointer data)
{
    (void)combo;
    (void)data;
    reset_view();
}

static void build_window(const char *host, int port)
{
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css,
        ".login {padding: 28px; background: @theme_base_color; border-radius: 14px;}"
        ".title {font-size: 17px; font-weight: bold;}"
        ".tile {background: #e4f5f2; padding: 10px; border-radius: 8px;}"
        ".tile label {color: #155955;}"
        ".metric {font-size: 16px; font-weight: bold;}"
        "button.suggested-action {background: #08685e; color: white;}"
        "button.suggested-action:hover {background: #09534d;}"
        "notebook tab:checked {box-shadow: inset 0 -3px #129387;}", -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(css),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
    ui.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(ui.window), "Flying Survey");
    gtk_window_set_default_size(GTK_WINDOW(ui.window), 980, 660);
    g_signal_connect(ui.window, "destroy", G_CALLBACK(close_window), NULL);
    Widget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(root), 20);
    gtk_container_add(GTK_CONTAINER(ui.window), root);
    Widget *header = row(root);
    text(header, "Flying Survey", "title");
    g_autofree char *address = g_strdup_printf("  /  %s:%d", host, port);
    text(header, address, NULL);

    ui.stack = pack(root, gtk_stack_new(), TRUE);
    ui.login = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_style_context_add_class(gtk_widget_get_style_context(ui.login), "login");
    gtk_widget_set_halign(ui.login, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(ui.login, GTK_ALIGN_CENTER);
    gtk_widget_set_size_request(ui.login, 365, -1);
    gtk_container_add(GTK_CONTAINER(ui.stack), ui.login);
    text(ui.login, "Khảo sát môi trường", "title");
    text(ui.login, "Tên đăng nhập", NULL);
    ui.user = field(ui.login, "Tên đăng nhập", FALSE);
    text(ui.login, "Mật khẩu", NULL);
    ui.password = field(ui.login, "Mật khẩu", TRUE);
    g_signal_connect(ui.password, "activate", G_CALLBACK(clicked), GINT_TO_POINTER(LOGIN));
    Widget *line = row(ui.login);
    gtk_box_set_homogeneous(GTK_BOX(line), TRUE);
    button(line, "Đăng nhập", LOGIN);
    button(line, "Đăng ký", REGISTER);
    button(ui.login, "Kiểm tra kết nối (PING)", PING);

    ui.panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_container_add(GTK_CONTAINER(ui.stack), ui.panel);
    line = row(ui.panel);
    ui.account = text(line, "", NULL);
    ui.devices = pack(line, gtk_combo_box_text_new(), TRUE);
    GtkCellRenderer *renderer = gtk_cell_renderer_text_new();
    g_object_set(renderer, "ellipsize", PANGO_ELLIPSIZE_END, "width-chars", 32, NULL);
    gtk_cell_layout_clear(GTK_CELL_LAYOUT(ui.devices));
    gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(ui.devices), renderer, TRUE);
    gtk_cell_layout_set_attributes(GTK_CELL_LAYOUT(ui.devices), renderer, "text", 0, NULL);
    button(line, "Làm mới danh sách", LIST);
    button(line, "Đăng xuất", LOGOUT);
    ui.tabs = pack(ui.panel, gtk_notebook_new(), TRUE);
    build_pages();
    ui.selection_handler = g_signal_connect(ui.devices, "changed", G_CALLBACK(changed), NULL);
    ui.status = text(root, "Sẵn sàng", NULL);
    gtk_label_set_line_wrap(GTK_LABEL(ui.status), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(ui.status), 90);
    reset_view();
    gtk_widget_show_all(ui.window);
    gtk_stack_set_visible_child(GTK_STACK(ui.stack), ui.login);
    gtk_widget_grab_focus(ui.user);
    g_timeout_add_seconds(2, refresh, NULL);
}

#ifndef GUI_TEST
int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN);
    char *host = NULL;
    int port = 9000;
    GOptionEntry options[] = {
        {"host", 0, 0, G_OPTION_ARG_STRING, &host, "Server IPv4", "IP"},
        {"port", 0, 0, G_OPTION_ARG_INT, &port, "Server port", "PORT"},
        {NULL}
    };
    GError *error = NULL;
    if (!gtk_init_with_args(&argc, &argv, NULL, options, NULL, &error)) {
        g_printerr("%s\n", error ? error->message : "Không mở được màn hình GTK");
        g_clear_error(&error);
        return 1;
    }
    if (port < 1 || port > 65535 || argc != 1) {
        g_printerr("Usage: %s [--host IPv4] [--port 1..65535]\n", argv[0]);
        return 1;
    }
    setlocale(LC_NUMERIC, "C");
    if (!host) host = g_strdup("127.0.0.1");
    client_app_init(&app, host, (uint16_t)port, 3000);
    build_window(host, port);
    gtk_main();
    client_app_close(&app);
    g_free(host);
    return 0;
}
#endif
