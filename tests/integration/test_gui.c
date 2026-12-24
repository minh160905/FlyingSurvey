#include <sys/prctl.h>
#include <glib/gstdio.h>
#define GUI_TEST
#include "../../src/gui.c"

/* Drive GTK through its main context using the real TCP endpoints. */
static void wait_for_result(void)
{
    gint64 deadline = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
    while (ui.busy) {
        g_assert_true(g_get_monotonic_time() < deadline);
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    g_print("%s\n", gtk_label_get_text(GTK_LABEL(ui.status)));
}

static void submit(Action action)
{
    run(action);
    wait_for_result();
}

static void fill(Widget *widget, const char *value)
{
    gtk_entry_set_text(GTK_ENTRY(widget), value);
}

static void check_cli(const char *client, const char *port)
{
    g_autoptr(GSubprocess) cli = g_subprocess_new(
        G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE, NULL,
        client, "--host", "127.0.0.1", "--port", port, NULL);
    g_assert_nonnull(cli);
    g_autofree char *output = NULL;
    const char *input = "1\ndemo_owner\nSurveyDemo01\n1\n5\nSIM-01\n8\nSIM-01\n"
                        "12\nSIM-01\n13\nSIM-01\ny\ny\n15\n0\n";
    g_assert_true(g_subprocess_communicate_utf8(cli, input, NULL, &output, NULL, NULL));
    g_assert_true(g_subprocess_get_successful(cli));
    g_assert_nonnull(strstr(output, "Hoan Kiem"));
    g_assert_nonnull(strstr(output, "SIM-02"));
    g_assert_null(strstr(output, "SIM-03"));
    g_assert_nonnull(strstr(output, "105.85640"));
    g_auto(GStrv) reports = g_strsplit(output, "[SIM-01 |", -1);
    /* One latest report, then all 105 history records. */
    g_assert_cmpuint(g_strv_length(reports), ==, 107);
    g_print("PASS: CLI + demo DB + three history pages\n");
}

static void check_demo(void)
{
    fill(ui.user, "demo_owner");
    fill(ui.password, "wrong_password");
    submit(LOGIN);
    g_assert_false(app.logged_in);
    fill(ui.password, "SurveyDemo01");
    g_signal_emit_by_name(ui.password, "activate");
    wait_for_result();
    g_assert_true(app.logged_in);
    g_assert_cmpuint(app.device_count, ==, 2);
    GtkComboBox *devices = GTK_COMBO_BOX(ui.devices);
    g_assert_false(gtk_combo_box_set_active_id(devices, "SIM-03"));
    g_assert_true(gtk_combo_box_set_active_id(devices, "SIM-01"));
    submit(ROUTE);
    g_assert_cmpuint(app.waypoint_count, ==, 4);
    submit(LATEST);
    g_assert_true(app.has_latest_report);
    int64_t timestamp = app.latest_report.measured_at;
    submit(HISTORY);
    for (int page = 0; page < 3; ++page) {
        if (page) {
            g_assert_true(gtk_widget_is_sensitive(ui.more));
            gtk_button_clicked(GTK_BUTTON(ui.more));
            wait_for_result();
        }
        g_assert_cmpuint(app.history_count, ==, page == 2 ? 5 : 50);
        for (size_t i = 0; i < app.history_count; ++i) {
            g_assert_cmpstr(app.history[i].device_id, ==, "SIM-01");
            g_assert_cmpint(app.history[i].measured_at, ==, timestamp);
            timestamp -= 2;
        }
    }
    g_assert_false(gtk_widget_is_sensitive(ui.more));
    g_assert_true(gtk_combo_box_set_active_id(devices, "SIM-02"));
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(ui.history)), ==, "");
    submit(LATEST);
    g_assert_false(app.has_latest_report);
    submit(HISTORY);
    g_assert_cmpuint(app.history_count, ==, 0);
    submit(ROUTE);
    g_assert_cmpuint(app.waypoint_count, ==, 0);
    submit(LOGOUT);
    fill(ui.user, "demo_guest");
    fill(ui.password, "SurveyDemo02");
    submit(LOGIN);
    g_assert_cmpuint(app.device_count, ==, 1);
    g_assert_cmpstr(selected(), ==, "SIM-03");
    submit(HISTORY);
    g_assert_cmpuint(app.history_count, ==, 12);
    g_assert_false(client_app_get_device(&app, "SIM-01"));
    g_assert_false(client_app_set_power(&app, "SIM-01", true));
    g_assert_false(client_app_delete_waypoint(&app, "SIM-01", 1));
    g_assert_false(client_app_fetch_report_history(&app, "SIM-01", 0));
    submit(LOGOUT);
    g_print("PASS: GUI + demo users, isolation, pagination, empty device\n");
}

static gboolean accept_dialog(gpointer unused)
{
    GList *windows = gtk_window_list_toplevels();
    for (GList *w = windows; w; w = w->next)
        if (GTK_IS_MESSAGE_DIALOG(w->data))
            gtk_dialog_response(GTK_DIALOG(w->data), unused ? GTK_RESPONSE_CANCEL : GTK_RESPONSE_ACCEPT);
    g_list_free(windows);
    return G_SOURCE_REMOVE;
}

static void exit_with_parent(gpointer unused)
{
    (void)unused;
    prctl(PR_SET_PDEATHSIG, SIGKILL);
}

static void capture(const char *name)
{
    const char *dir = g_getenv("GUI_SCREENSHOTS");
    if (!dir) return;
    for (int i = 0; i < 20; i++) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(10000);
    }
    GdkWindow *window = gtk_widget_get_window(ui.window);
    g_autoptr(GdkPixbuf) image = gdk_pixbuf_get_from_window(window, 0, 0,
        gdk_window_get_width(window), gdk_window_get_height(window));
    g_autofree char *path = g_build_filename(dir, name, NULL);
    g_assert_true(gdk_pixbuf_save(image, path, "png", NULL, NULL));
}

static GSubprocess *server, *sim;
static void stop_children(void)
{
    if (sim) {
        g_subprocess_force_exit(sim);
        g_subprocess_wait(sim, NULL, NULL);
        g_clear_object(&sim);
    }
    if (server) {
        g_subprocess_force_exit(server);
        g_subprocess_wait(server, NULL, NULL);
        g_clear_object(&server);
    }
}

int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN);
    gtk_init(&argc, &argv);
    setlocale(LC_NUMERIC, "C");
    GSocketListener *listener = g_socket_listener_new();
    guint16 port = g_socket_listener_add_any_inet_port(listener, NULL, NULL);
    g_assert_cmpuint(port, >, 0);
    g_object_unref(listener);
    char service[8];
    g_snprintf(service, sizeof service, "%u", port);
    const char *host = "127.0.0.1";
    g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE);
    g_subprocess_launcher_set_child_setup(launcher, exit_with_parent, NULL, NULL);
    g_assert_cmpint(argc, ==, 5);
    g_autofree char *dir = g_dir_make_tmp("flying-survey-XXXXXX", NULL);
    g_assert_nonnull(dir);
    g_autofree char *db = g_build_filename(dir, "fixture.db", NULL);
    g_autoptr(GSubprocess) seed = g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, NULL, argv[3], db, NULL);
    g_assert_nonnull(seed);
    g_assert_true(g_subprocess_wait_check(seed, NULL, NULL));
    g_autoptr(GSubprocess) duplicate = g_subprocess_new(G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL,
                                                        argv[3], db, NULL);
    g_assert_nonnull(duplicate);
    g_assert_true(g_subprocess_wait(duplicate, NULL, NULL));
    g_assert_cmpint(g_subprocess_get_exit_status(duplicate), ==, 1);
    server = g_subprocess_launcher_spawn(launcher, NULL, argv[1], "--host", host,
                              "--port", service, "--db", db, NULL);
    g_assert_nonnull(server);
    client_app_init(&app, host, port, 3000);
    build_window(host, port);
    g_assert_false(gtk_entry_get_visibility(GTK_ENTRY(ui.password)));
    capture("login.png");
    submit(LOGIN);
    g_assert_false(app.logged_in);
    for (int i = 0; i < 20; i++) {
        submit(PING);
        if (strstr(app.last_message, "Đã nhận PONG")) break;
        g_usleep(100000);
    }
    check_cli(argv[4], service);
    check_demo();
    fill(ui.user, "gui_owner");
    fill(ui.password, "original_password");
    submit(REGISTER);
    fill(ui.password, "original_password");
    submit(LOGIN);
    g_assert_true(app.logged_in);
    g_assert_true(gtk_stack_get_visible_child(GTK_STACK(ui.stack)) == ui.panel);
    fill(ui.id, "GUI-01");
    fill(ui.name, "Survey");
    submit(ADD);
    g_assert_cmpstr(selected(), ==, "GUI-01");
    fill(ui.name, "Survey 2");
    submit(RENAME);
    g_assert_cmpstr(app.devices[0].name, ==, "Survey 2");
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.lat), 21.02);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.lon), 105.85);
    submit(INSERT);
    g_assert_cmpuint(app.waypoint_count, ==, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.lat), 21.03);
    submit(EDIT);
    g_assert_cmpfloat_with_epsilon(app.waypoints[0].latitude, 21.03, 0.00001);
    sim = g_subprocess_launcher_spawn(launcher, NULL, argv[2], "--host", host,
                           "--port", service, "--device-id", "GUI-01", NULL);
    g_assert_nonnull(sim);
    for (int i = 0; i < 15 && !app.has_latest_report; i++) {
        g_usleep(250000);
        submit(LATEST);
    }
    g_assert_true(app.has_latest_report);
    g_assert_nonnull(strstr(gtk_label_get_text(GTK_LABEL(ui.stamp)), "GPS"));
    submit(POWER_ON);
    g_assert_nonnull(strstr(app.last_detail, "|ON|"));
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.speed), 5);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.altitude), 50);
    submit(CONTROL);
    g_assert_nonnull(strstr(app.last_detail, "|5.0|50.0"));
    g_autofree char *title = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(ui.devices));
    g_assert_nonnull(strstr(title, "ONLINE"));
    capture("device.png");
    gtk_notebook_set_current_page(GTK_NOTEBOOK(ui.tabs), 2);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.live), TRUE);
    gint64 deadline = g_get_monotonic_time() + 8 * G_TIME_SPAN_SECOND;
    while (ui.busy || app.latest_report.speed_m_s < 0.1) {
        g_assert_true(g_get_monotonic_time() < deadline);
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.live), FALSE);
    submit(HISTORY);
    capture("reports.png");
    g_assert_cmpuint(app.history_count, >, 0);
    submit(POWER_OFF);
    g_assert_nonnull(strstr(app.last_detail, "|OFF|"));
    g_idle_add(accept_dialog, GINT_TO_POINTER(1));
    submit(DROP);
    submit(ROUTE);
    g_assert_cmpuint(app.waypoint_count, ==, 1);
    g_idle_add(accept_dialog, NULL);
    submit(DROP);
    g_assert_cmpuint(app.waypoint_count, ==, 0);
    g_idle_add(accept_dialog, NULL);
    submit(REMOVE);
    g_assert_null(selected());
    fill(ui.current, "original_password");
    fill(ui.replacement, "updated_password");
    fill(ui.confirm, "updated_password");
    submit(PASSWORD);
    submit(LOGOUT);
    g_assert_false(app.logged_in);
    fill(ui.password, "updated_password");
    submit(LOGIN);
    g_assert_true(app.logged_in);
    stop_children();
    submit(LIST);
    g_assert_false(ui.busy);
    g_assert_false(app.logged_in);
    g_assert_true(gtk_stack_get_visible_child(GTK_STACK(ui.stack)) == ui.login);
    g_assert_true(gtk_widget_get_sensitive(ui.stack));
    client_app_close(&app);
    g_assert_cmpint(g_remove(db), ==, 0);
    g_assert_cmpint(g_rmdir(dir), ==, 0);
    g_print("PASS: GUI + TCP + simulator\n");
    return 0;
}
