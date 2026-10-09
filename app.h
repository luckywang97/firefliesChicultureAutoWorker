#ifndef APP_H
#define APP_H

#include <stddef.h>

/* ---- Generic flag helpers ---- */

#define FLAG_HAS(v, f)  (((v) & (f)) != 0)
#define FLAG_SET(v, f)  ((v) |=  (f))
#define FLAG_CLR(v, f)  ((v) &= ~(f))
#define FLAG_TOG(v, f)  ((v) ^=  (f))
#define FLAG_PUT(v, f, on) ((on) ? FLAG_SET(v, f) : FLAG_CLR(v, f))

/* ---- Session (cookies) ---- */

typedef struct {
    char **cookies;
    int    count;
} session_t;

void session_free(session_t *s);

/* ---- Quiz types ---- */

typedef struct {
    char  *id;
    char  *question;
    char  *format;
    char **choices;
    unsigned answer         : 8;   /* 0..255 */
    unsigned choice_count   : 8;   /* 0..255 */
    unsigned random_answers : 1;
} question_t;

typedef struct {
    char       *id;
    char       *lv;
    question_t *questions;
    int         question_count;
} assignment_t;

void assignment_free(assignment_t *a);

/* ---- Quiz option (bit-packed; layout defined in app_auto.c) ---- */

/* ---- HTTP client (app_http.c) ---- */

/* app_do_request flags */
#define REQ_FOLLOW  (1u << 0)   /* follow redirects */

/* app_fetch_answers flags */
#define ANS_RANDOMIZE (1u << 0) /* pick random answers instead of the real ones */

typedef struct {
    char  *body;
    size_t body_len;
    long   status_code;
    char **cookies;
    int    cookie_count;
    char  *error;
} http_result_t;

http_result_t *app_do_request(const char *method, const char *url,
                              const char *referer, const session_t *sess,
                              const char *body, unsigned flags);
int  http_result_ok(http_result_t *r, char **err_out);
void http_result_free(http_result_t *r);
void curl_global_setup(void);
void curl_global_teardown(void);

/* ---- Remote API ---- */

int   app_login         (const char *email, const char *password,
                         session_t *out, char **err_out);
char *app_check_session (const session_t *s, char **err_out);

int   app_fetch_assignment_id(const session_t *s, const char *date,
                              assignment_t *out, char **err_out);
int   app_fetch_answers      (const session_t *s, assignment_t *a,
                              unsigned flags, char **err_out);
char *app_submit_answers     (const session_t *s, const assignment_t *a,
                              char **err_out);
char *app_submit_extra_read  (const session_t *s, const assignment_t *a,
                              char **err_out);

char *app_auto_quiz(int option,
                    const session_t *user, const session_t *admin,
                    char **err_out);

/* Pack a target date + flags into the bit-layout app_auto_quiz expects.
 * ymd is YYYYMMDD (e.g. 20260621). Defined in app_auto.c. */
int   quiz_option_pack(int ymd, int perfect, int extra_read);

/* ---- Session persistence (config.c) ---- */

void config_load(session_t *user, session_t *admin);
void config_save(const session_t *user, const session_t *admin);

/* ---- Terminal UI (tui.c) ---- */

int tui_run(void);

#endif
