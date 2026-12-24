/* Merge gcov -t -b -c output. The GUI test includes gui.c and the short-write
 * server recompiles main.c, so count each source location only once. */
#define _POSIX_C_SOURCE 200809L
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    guint lines, hit, branches, taken;
} Counts;

typedef struct {
    GHashTable *lines, *branches;
} File;

static void record(GHashTable *table, guint line, guint index, gboolean hit)
{
    guint64 key = ((guint64)line << 32) | index;
    if (hit || !g_hash_table_contains(table, &key)) {
        guint64 *saved = g_new(guint64, 1);
        *saved = key;
        g_hash_table_replace(table, saved, GINT_TO_POINTER(hit));
    }
}

static guint hits(GHashTable *table)
{
    GHashTableIter it;
    gpointer value;
    guint n = 0;
    g_hash_table_iter_init(&it, table);
    while (g_hash_table_iter_next(&it, NULL, &value))
        if (value) ++n;
    return n;
}

static void report(const char *name, Counts c)
{
    printf("%-32s %5u/%-5u %6.2f%%    %5u/%-5u %6.2f%%\n", name,
           c.hit, c.lines, c.lines ? 100.0 * c.hit / c.lines : 0.0,
           c.taken, c.branches, c.branches ? 100.0 * c.taken / c.branches : 0.0);
}

int main(int argc, char **argv)
{
    if (argc < 2) return 1;
    g_autoptr(GHashTable) files = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    for (int i = 1; i < argc; ++i) {
        File *f = g_new0(File, 1);
        f->lines = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
        f->branches = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
        g_hash_table_insert(files, g_canonicalize_filename(argv[i], NULL), f);
    }

    char *row = NULL;
    size_t size = 0;
    File *file = NULL;
    guint line = 0;
    while (getline(&row, &size, stdin) >= 0) {
        char *s = g_strstrip(row);
        if (g_str_has_prefix(s, "-:") && strstr(s, ":Source:")) {
            g_autofree char *path = g_canonicalize_filename(strstr(s, ":Source:") + 8, NULL);
            file = g_hash_table_lookup(files, path);
            line = 0;
            continue;
        }
        if (!file) continue;
        guint index;
        unsigned long long taken = 0;
        if (sscanf(s, "branch %u taken %llu", &index, &taken) >= 1) {
            if (line) record(file->branches, line, index, taken != 0);
            continue;
        }
        char count[32];
        int offset = 0;
        if (sscanf(s, "%31[^:]:%u:%n", count, &line, &offset) == 2 && offset && line &&
            count[0] != '-') {
            record(file->lines, line, 0, g_ascii_strtoull(count, NULL, 10) > 0);
        }
    }
    free(row);
    if (ferror(stdin)) return 1;

    Counts app = {0}, total = {0};
    printf("%-32s %19s    %19s\n", "Source", "Lines executed", "Branches taken");
    for (int i = 1; i < argc; ++i) {
        g_autofree char *path = g_canonicalize_filename(argv[i], NULL);
        File *f = g_hash_table_lookup(files, path);
        Counts c = {g_hash_table_size(f->lines), hits(f->lines),
                    g_hash_table_size(f->branches), hits(f->branches)};
        g_hash_table_destroy(f->lines);
        g_hash_table_destroy(f->branches);
        if (!c.lines || (!strcmp(argv[i], "src/gui.c") && !c.hit)) {
            fprintf(stderr, "Missing coverage for %s\n", argv[i]);
            return 1;
        }
        report(argv[i], c);
        total.lines += c.lines;
        total.hit += c.hit;
        total.branches += c.branches;
        total.taken += c.taken;
        if (g_str_has_prefix(argv[i], "src/")) {
            app.lines += c.lines;
            app.hit += c.hit;
            app.branches += c.branches;
            app.taken += c.taken;
        }
    }
    if (!total.branches) return 1;
    report("Application (including GUI)", app);
    report("Total (application + tools)", total);
    return 0;
}
