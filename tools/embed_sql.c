#include <stdio.h>
#include <stdlib.h>

int main(int argc, char *argv[])
{
    if (argc != 3) {
        fprintf(stderr, "Usage: %s <input.sql> <output.h>\n", argv[0]);
        return EXIT_FAILURE;
    }

    FILE *in = fopen(argv[1], "rb");
    if (!in) {
        perror(argv[1]);
        return EXIT_FAILURE;
    }

    FILE *out = fopen(argv[2], "wb");
    if (!out) {
        perror(argv[2]);
        fclose(in);
        return EXIT_FAILURE;
    }

    if (fputs("static const char survey_schema_sql[] =\n    \"", out) == EOF) {
        perror(argv[2]);
        fclose(in);
        fclose(out);
        return EXIT_FAILURE;
    }

    int ch;
    while ((ch = fgetc(in)) != EOF) {
        int rc = 0;
        if (ch == '\r') {
            continue;
        } else if (ch == '\\') {
            rc = fputs("\\\\", out);
        } else if (ch == '"') {
            rc = fputs("\\\"", out);
        } else if (ch == '\n') {
            rc = fputs("\\n\"\n    \"", out);
        } else if (ch >= 32 && ch <= 126) {
            rc = fputc(ch, out);
        } else {
            rc = fprintf(out, "\\x%02x", (unsigned)(unsigned char)ch);
        }
        if (rc == EOF || rc < 0) {
            perror(argv[2]);
            fclose(in);
            fclose(out);
            return EXIT_FAILURE;
        }
    }

    if (ferror(in) || fputs("\";\n", out) == EOF || fclose(out) != 0) {
        perror(argv[2]);
        fclose(in);
        return EXIT_FAILURE;
    }

    fclose(in);
    return EXIT_SUCCESS;
}
