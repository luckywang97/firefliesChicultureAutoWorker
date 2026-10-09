#include "app.h"

#include <cJSON.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int app_login(const char *email, const char *password,
              session_t *out, char **err_out) {
    *err_out = NULL;
    out->cookies = NULL;
    out->count   = 0;

    cJSON *payload = cJSON_CreateObject();
    cJSON_AddStringToObject(payload, "email", email);
    cJSON_AddStringToObject(payload, "password", password);
    cJSON_AddNumberToObject(payload, "web", 1);
    cJSON_AddBoolToObject(payload, "persist", 1);
    char *body = cJSON_PrintUnformatted(payload);
    cJSON_Delete(payload);

    http_result_t *r = app_do_request(
        "POST", "https://fireflies.chiculture.org.hk/api/core/auth",
        "https://fireflies.chiculture.org.hk/",
        NULL, body, 0);
    free(body);

    if (!http_result_ok(r, err_out)) return -1;
    if (r->cookie_count == 0) {
        *err_out = strdup("No cookies in response");
        http_result_free(r);
        return -1;
    }

    out->count   = r->cookie_count;
    out->cookies = malloc(sizeof(char *) * (size_t)out->count);
    for (int i = 0; i < out->count; i++)
        out->cookies[i] = strdup(r->cookies[i]);

    http_result_free(r);
    return 0;
}

char *app_check_session(const session_t *s, char **err_out) {
    *err_out = NULL;

    http_result_t *r = app_do_request(
        "GET", "https://fireflies.chiculture.org.hk/api/core/users/self",
        "https://fireflies.chiculture.org.hk/app",
        s, NULL, REQ_FOLLOW);

    if (!http_result_ok(r, err_out)) return NULL;

    cJSON *json = cJSON_Parse(r->body);
    http_result_free(r);
    if (!json) { *err_out = strdup("Failed to parse user data"); return NULL; }

    cJSON *name_obj = cJSON_GetObjectItem(json, "name");
    cJSON *full_obj = name_obj ? cJSON_GetObjectItem(name_obj, "full") : NULL;
    cJSON *zhhk = full_obj ? cJSON_GetObjectItem(full_obj, "zhhk") : NULL;
    cJSON *en   = full_obj ? cJSON_GetObjectItem(full_obj, "en")   : NULL;

    const char *zh_str = (zhhk && cJSON_IsString(zhhk)) ? zhhk->valuestring : "";
    const char *en_str = (en   && cJSON_IsString(en))   ? en->valuestring   : "";

    char *full_name;
    if (en_str[0]) {
        full_name = malloc(strlen(zh_str) + strlen(en_str) + 4);
        sprintf(full_name, "%s (%s)", zh_str, en_str);
    } else {
        full_name = strdup(zh_str);
    }

    cJSON_Delete(json);
    return full_name;
}
