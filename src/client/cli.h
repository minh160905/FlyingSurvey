#ifndef FLYING_SURVEY_CLIENT_CLI_H
#define FLYING_SURVEY_CLIENT_CLI_H

#include <stdio.h>
#include "client_app.h"

/* Runs the interactive CLI loop reading from in and writing to out.
 * Returns 0 on normal exit. */
int client_cli_run(struct client_app *app, FILE *in, FILE *out);

#endif
