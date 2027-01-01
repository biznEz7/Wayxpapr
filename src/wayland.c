/* Wayland backend: starts the program that shows the wallpaper and replaces the one
 * before it. That is a copy of wayxpapr itself (background.c) or else swaybg. */
#include "wayxpapr.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

static void silence(int fd)
{
    int null = open("/dev/null", O_RDWR);
    dup2(null, fd);
    if (null > STDERR_FILENO)
        close(null);
}

static GPtrArray *swaybg_command(const char *program, const Config *config)
{
    GPtrArray *command = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(command, g_strdup(program));
    for (guint i = 0; i < config->outputs->len; i++) {
        const Wallpaper *w = g_ptr_array_index(config->outputs, i);
        g_autofree char *path = expand_path(w->file);
        gboolean usable = w->mode != MODE_SOLID;
        if (usable && (!*w->file || !g_file_test(path, G_FILE_TEST_IS_REGULAR))) {
            g_printerr("wayxpapr: image not found: %s; using the background color\n", w->file);
            usable = FALSE;
        }
        g_ptr_array_add(command, g_strdup("-o"));
        g_ptr_array_add(command, g_strdup(w->output));
        g_ptr_array_add(command, g_strdup("-c"));
        g_ptr_array_add(command, g_strdup_printf("#%06x", w->color));
        g_ptr_array_add(command, g_strdup("-m"));
        g_ptr_array_add(command, g_strdup(usable ? mode_ids[w->mode] : "solid_color"));
        if (usable) {
            g_ptr_array_add(command, g_strdup("-i"));
            g_ptr_array_add(command, g_steal_pointer(&path));
        }
    }
    g_ptr_array_add(command, NULL);
    return command;
}

/* ---- swaybg ---- */

/* The last line swaybg wrote before it stopped. */
static char *last_line(int log)
{
    char text[4096];
    off_t size = lseek(log, 0, SEEK_END);
    off_t start = MAX(0, size - (off_t)sizeof text + 1);
    ssize_t length = pread(log, text, sizeof text - 1, start);
    text[MAX(0, length)] = '\0';
    g_strchomp(text);
    const char *line = strrchr(text, '\n');
    line = line ? line + 1 : text;
    return g_utf8_make_valid(*line ? line : "no reason given", -1);
}

static pid_t start_swaybg(const char *program, const Config *config, GError **error)
{
    g_autoptr(GPtrArray) command = swaybg_command(program, config);
    g_autofree char *log_name = NULL;
    int log = g_file_open_tmp("wayxpapr-XXXXXX", &log_name, error);
    if (log < 0)
        return 0;
    unlink(log_name);

    pid_t pid = fork();
    if (pid == 0) {
        setsid(); /* keep running after wayxpapr exits */
        silence(STDIN_FILENO);
        silence(STDOUT_FILENO);
        dup2(log, STDERR_FILENO);
        execv(program, (char **)command->pdata);
        _exit(127);
    }
    if (pid < 0) {
        g_set_error(error, WAYXPAPR_ERROR, 0, "can't start swaybg: %s", g_strerror(errno));
        pid = 0;
    }

    /* It doesn't say when it has drawn, so give it time to draw or to fail. */
    for (int i = 0; pid && i < 12; i++) {
        g_usleep(50 * 1000);
        if (waitpid(pid, NULL, WNOHANG) == pid) {
            g_autofree char *reason = last_line(log);
            g_set_error(error, WAYXPAPR_ERROR, 0, "swaybg stopped: %s", reason);
            pid = 0;
        }
    }
    close(log);
    return pid;
}

/* ---- The built-in renderer ---- */

#define PROCESS_NAME "wayxpapr-bg" /* at most 15 characters */
#define READY "ready"
enum { START_TIMEOUT_MS = 30 * 1000 };

static void report_ready(gpointer data)
{
    int *report = data;
    if (write(*report, READY, strlen(READY)) < 0)
        _exit(1);
    close(*report);
    /* Whoever started wayxpapr may be waiting for its output to end. */
    silence(STDOUT_FILENO);
    silence(STDERR_FILENO);
}

static pid_t start_builtin(const Config *config, GError **error)
{
    int report[2];
    if (pipe(report) < 0) {
        g_set_error(error, WAYXPAPR_ERROR, 0, "can't make a pipe: %s", g_strerror(errno));
        return 0;
    }
    pid_t pid = fork();
    if (pid == 0) {
        g_autoptr(GError) problem = NULL;
        close(report[0]);
        setsid(); /* keep running after this wayxpapr exits */
        prctl(PR_SET_NAME, PROCESS_NAME);
        silence(STDIN_FILENO);
        if (!run_background(config, report_ready, &report[1], &problem)) {
            if (write(report[1], problem->message, strlen(problem->message)) < 0)
                _exit(2);
            _exit(1);
        }
        _exit(0);
    }
    close(report[1]);
    if (pid < 0) {
        g_set_error(error, WAYXPAPR_ERROR, 0, "can't start: %s", g_strerror(errno));
        close(report[0]);
        return 0;
    }

    /* The other side sends READY or what went wrong, then closes its end. */
    g_autoptr(GString) answer = g_string_new(NULL);
    gint64 deadline = g_get_monotonic_time() + START_TIMEOUT_MS * G_GINT64_CONSTANT(1000);
    for (;;) {
        char text[256];
        struct pollfd wait = {.fd = report[0], .events = POLLIN};
        gint64 left = (deadline - g_get_monotonic_time()) / 1000;
        if (left <= 0 || poll(&wait, 1, (int)left) == 0) {
            kill(pid, SIGKILL);
            g_string_assign(answer, "the compositor did not answer");
            break;
        }
        ssize_t length = read(report[0], text, sizeof text);
        if (length < 0 && errno == EINTR)
            continue;
        if (length <= 0)
            break;
        g_string_append_len(answer, text, length);
    }
    close(report[0]);
    if (g_str_equal(answer->str, READY))
        return pid;
    waitpid(pid, NULL, 0);
    g_set_error(error, WAYXPAPR_ERROR, 0, "%s",
                answer->len ? answer->str : "the wallpaper process stopped unexpectedly");
    return 0;
}

/* ---- Taking over from the last one ---- */

static gboolean is_ours(pid_t pid)
{
    g_autofree char *path = g_strdup_printf("/proc/%d/comm", (int)pid);
    g_autofree char *name = NULL;
    return g_file_get_contents(path, &name, NULL, NULL) &&
           (strstr(name, "swaybg") || g_str_has_prefix(name, PROCESS_NAME));
}

static gboolean take_over(pid_t pid, GError **error)
{
    const char *socket = g_getenv("WAYLAND_DISPLAY");
    g_autofree char *display = g_path_get_basename(socket && *socket ? socket : "wayland-0");
    g_autofree char *file_name =
        g_strdup_printf("wayxpapr-%u-%s.pid", (unsigned)getuid(), display);
    g_autofree char *path = g_build_filename(g_get_user_runtime_dir(), file_name, NULL);
    g_autofree char *old_text = NULL;
    if (g_file_get_contents(path, &old_text, NULL, NULL)) {
        pid_t old = (pid_t)g_ascii_strtoll(old_text, NULL, 10);
        if (old > 1 && old != pid && is_ours(old)) {
            g_usleep(100 * 1000); /* let the new one reach the screen, to avoid a flash */
            kill(old, SIGTERM);
        }
    }
    g_autofree char *new_text = g_strdup_printf("%d", (int)pid);
    return g_file_set_contents(path, new_text, -1, error);
}

gboolean apply_wayland(const Config *config, gboolean use_swaybg, GError **error)
{
    g_autofree char *program = g_find_program_in_path("swaybg");
    g_autoptr(GError) problem = NULL;
    pid_t pid = 0;

    if (use_swaybg && !program)
        g_set_error(&problem, WAYXPAPR_ERROR, 0, "swaybg is not installed");
    else if (use_swaybg)
        pid = start_swaybg(program, config, &problem);
    else
        pid = start_builtin(config, &problem);

    if (!pid && !use_swaybg && program) {
        pid = start_swaybg(program, config, NULL);
        if (pid)
            g_printerr("wayxpapr: used swaybg, because %s\n", problem->message);
    }
    if (!pid) {
        g_propagate_error(error, g_steal_pointer(&problem));
        return FALSE;
    }
    return take_over(pid, error);
}
