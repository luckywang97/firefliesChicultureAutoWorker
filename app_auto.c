#include "app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Quiz option bit-layout
 *   bit 0    OPT_PERFECT     submit perfect answers (needs admin cookies)
 *   bit 1    OPT_EXTRA_READ  also submit extra-read
 *   bits 2+  date            target date as YYYYMMDD                          */
#define OPT_PERFECT    (1 << 0)
#define OPT_EXTRA_READ (1 << 1)
#define OPT_DATE_SHIFT 2

int quiz_option_pack(int ymd, int perfect, int extra_read) {
    int option = ymd << OPT_DATE_SHIFT;
    FLAG_PUT(option, OPT_PERFECT,    perfect);
    FLAG_PUT(option, OPT_EXTRA_READ, extra_read);
    return option;
}

static char *step_err_msg(int step, char *detail) {
    size_t len = strlen(detail) + 32;
    char *msg = malloc(len);
    snprintf(msg, len, "Step %d failed: %s", step, detail);
    free(detail);
    return msg;
}

char *app_auto_quiz(int option, const session_t *user, const session_t *admin,
                    char **err_out) {
    *err_out = NULL;

    assignment_t  a          = {0};
    char         *step_err   = NULL;
    char         *submit_res = NULL;
    char         *extra_res  = NULL;
    int           step       = 0;

    step = 1;
    int ymd = option >> OPT_DATE_SHIFT;
    char date[11];
    snprintf(date, sizeof(date), "%04d-%02d-%02d",
             ymd / 10000, (ymd / 100) % 100, ymd % 100);
    if (app_fetch_assignment_id(user, date, &a, &step_err) < 0) goto fail;

    step = 2;
    int perfect = FLAG_HAS(option, OPT_PERFECT);
    if (app_fetch_answers(perfect ? admin : user, &a,
                          perfect ? 0 : ANS_RANDOMIZE, &step_err) < 0) goto fail;

    step = 3;
    submit_res = app_submit_answers(user, &a, &step_err);
    if (!submit_res) goto fail;

    step = 4;
    extra_res = FLAG_HAS(option, OPT_EXTRA_READ)
        ? app_submit_extra_read(user, &a, &step_err)
        : strdup("skipped");
    if (!extra_res) goto fail;

    /* Success */
    char *result = malloc(strlen(submit_res) + strlen(extra_res) + 32);
    sprintf(result, "Result: %s | Extra read: %s", submit_res, extra_res);
    free(submit_res);
    free(extra_res);
    assignment_free(&a);
    return result;

fail:
    *err_out = step_err_msg(step, step_err);
    free(submit_res);
    free(extra_res);
    assignment_free(&a);
    return NULL;
}
