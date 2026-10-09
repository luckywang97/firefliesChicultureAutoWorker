#include "app.h"

#include <cJSON.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define BASE_URL "https://fireflies.chiculture.org.hk"

/* ---- assignment_t lifecycle ---- */

static void questions_free(question_t *qs, int n) {
    if (!qs) return;
    for (int i = 0; i < n; i++) {
        free(qs[i].id);
        free(qs[i].question);
        free(qs[i].format);
        for (int j = 0; j < qs[i].choice_count; j++) free(qs[i].choices[j]);
        free(qs[i].choices);
    }
    free(qs);
}

void assignment_free(assignment_t *a) {
    if (!a) return;
    free(a->id);
    free(a->lv);
    questions_free(a->questions, a->question_count);
    a->id = a->lv = NULL;
    a->questions = NULL;
    a->question_count = 0;
}

/* ---- shared helpers ---- */

static question_t *parse_questions(const char *body, int *out_count, char **err_out) {
    *out_count = 0;

    cJSON *json = cJSON_Parse(body);
    if (!json) { *err_out = strdup("Failed to parse JSON"); return NULL; }

    cJSON *article = cJSON_GetObjectItem(json, "article");
    cJSON *arr     = article ? cJSON_GetObjectItem(article, "questions") : NULL;
    if (!arr || !cJSON_IsArray(arr)) {
        *err_out = strdup("No questions array in response");
        cJSON_Delete(json);
        return NULL;
    }

    int n = cJSON_GetArraySize(arr);
    if (n == 0) { cJSON_Delete(json); return NULL; }

    question_t *qs = calloc((size_t)n, sizeof(*qs));
    for (int i = 0; i < n; i++) {
        cJSON *q = cJSON_GetArrayItem(arr, i);

        cJSON *qid = cJSON_GetObjectItem(q, "_id");
        cJSON *qt  = cJSON_GetObjectItem(q, "question");
        cJSON *fmt = cJSON_GetObjectItem(q, "format");
        cJSON *ch  = cJSON_GetObjectItem(q, "choices");
        cJSON *ra  = cJSON_GetObjectItem(q, "randomAnswers");
        cJSON *ans = cJSON_GetObjectItem(q, "answer");

        qs[i].id             = strdup(cJSON_IsString(qid) ? qid->valuestring : "");
        qs[i].question       = strdup(cJSON_IsString(qt)  ? qt->valuestring  : "");
        qs[i].format         = strdup(cJSON_IsString(fmt) ? fmt->valuestring : "");
        qs[i].random_answers = cJSON_IsTrue(ra) ? 1 : 0;
        qs[i].answer         = cJSON_IsNumber(ans) ? ans->valueint : 0;

        if (ch && cJSON_IsArray(ch)) {
            int cc = cJSON_GetArraySize(ch);
            qs[i].choice_count = (unsigned)cc;
            qs[i].choices = malloc(sizeof(char *) * (size_t)cc);
            for (int j = 0; j < cc; j++) {
                cJSON *c = cJSON_GetArrayItem(ch, j);
                qs[i].choices[j] = strdup(cJSON_IsString(c) ? c->valuestring : "");
            }
        }
    }

    *out_count = n;
    cJSON_Delete(json);
    return qs;
}

static char *post_json(const char *url, const char *ref,
                       const session_t *s, cJSON *payload, char **err_out) {
    char *body = cJSON_PrintUnformatted(payload);
    cJSON_Delete(payload);

    http_result_t *r = app_do_request("POST", url, ref, s, body, REQ_FOLLOW);
    free(body);
    if (!http_result_ok(r, err_out)) return NULL;

    char *resp = r->body ? strdup(r->body) : strdup("");
    http_result_free(r);
    return resp;
}

/* ---- remote API calls ---- */

int app_fetch_assignment_id(const session_t *s, const char *date,
                            assignment_t *out, char **err_out) {
    *err_out = NULL;
    out->id = out->lv = NULL;
    out->questions = NULL;
    out->question_count = 0;

    char url[256], ref[256];
    snprintf(url, sizeof(url), BASE_URL "/api/quiz/assignments/%s", date);
    snprintf(ref, sizeof(ref), BASE_URL "/app/assignments/%s", date);

    http_result_t *r = app_do_request("GET", url, ref, s, NULL, REQ_FOLLOW);
    if (!http_result_ok(r, err_out)) return -1;

    cJSON *json = cJSON_Parse(r->body);
    http_result_free(r);
    if (!json) { *err_out = strdup("Failed to parse JSON"); return -1; }

    cJSON *id = cJSON_GetObjectItem(json, "id");
    cJSON *lv = cJSON_GetObjectItem(json, "lv");
    out->id = strdup(cJSON_IsString(id) ? id->valuestring : "");
    out->lv = strdup(cJSON_IsString(lv) ? lv->valuestring : "");
    cJSON_Delete(json);

    if (!out->id[0]) {
        *err_out = strdup("Empty assignment ID");
        assignment_free(out);
        return -1;
    }
    return 0;
}

int app_fetch_answers(const session_t *s, assignment_t *a,
                      unsigned flags, char **err_out) {
    *err_out = NULL;
    questions_free(a->questions, a->question_count);
    a->questions = NULL;
    a->question_count = 0;

    char url[256], ref[256];
    snprintf(url, sizeof(url), BASE_URL "/api/quiz/assignments/%s", a->id);
    snprintf(ref, sizeof(ref), BASE_URL "/%s/assignments/%s",
             FLAG_HAS(flags, ANS_RANDOMIZE) ? "app" : "admin", a->id);

    http_result_t *r = app_do_request("GET", url, ref, s, NULL, REQ_FOLLOW);
    if (!http_result_ok(r, err_out)) return -1;

    a->questions = parse_questions(r->body, &a->question_count, err_out);
    http_result_free(r);
    if (!a->questions) return -1;

    if (FLAG_HAS(flags, ANS_RANDOMIZE)) {
        srand((unsigned)time(NULL));
        for (int i = 0; i < a->question_count; i++)
            if (a->questions[i].choice_count > 0)
                a->questions[i].answer = rand() % a->questions[i].choice_count;
    }
    return 0;
}

char *app_submit_answers(const session_t *s, const assignment_t *a, char **err_out) {
    *err_out = NULL;

    cJSON *payload = cJSON_CreateObject();
    cJSON *answers = cJSON_CreateArray();

    for (int i = 0; i < a->question_count; i++) {
        const question_t *q = &a->questions[i];
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "question", q->id);
        cJSON_AddStringToObject(item, "format",   q->format);

        char buf[16];
        snprintf(buf, sizeof(buf), "%d", q->answer);
        cJSON_AddStringToObject(item, "answered", buf);
        cJSON_AddItemToObject(item, "answeredSeq", cJSON_CreateArray());

        cJSON *randoms = cJSON_CreateArray();
        for (int j = 0; j < q->choice_count; j++) {
            char idx[16];
            snprintf(idx, sizeof(idx), "%d", j);
            cJSON_AddItemToArray(randoms, cJSON_CreateString(idx));
        }
        cJSON_AddItemToObject(item, "randoms", randoms);
        cJSON_AddItemToArray(answers, item);
    }

    cJSON_AddItemToObject(payload, "answers", answers);
    cJSON_AddStringToObject(payload, "assignment", a->id);

    char ref[256];
    snprintf(ref, sizeof(ref), BASE_URL "/app/assignments/%s", a->id);
    return post_json(BASE_URL "/api/quiz/answers", ref, s, payload, err_out);
}

char *app_submit_extra_read(const session_t *s, const assignment_t *a, char **err_out) {
    *err_out = NULL;

    cJSON *payload = cJSON_CreateObject();
    cJSON_AddStringToObject(payload, "assignment", a->id);
    cJSON_AddStringToObject(payload, "lv", a->lv);

    char ref[256];
    snprintf(ref, sizeof(ref), BASE_URL "/app/assignments/%s", a->id);
    return post_json(BASE_URL "/api/quiz/answers/extra-read", ref, s, payload, err_out);
}
