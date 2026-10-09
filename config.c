#include "app.h"

#include <cJSON.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Persists the two session cookie sets to a JSON file in the user's home /
 * AppData directory. This replaces the browser localStorage the old web UI
 * used; the backend itself remains stateless. */

static void config_path(char *buf, size_t n) {
#ifdef _WIN32
    const char *base = getenv("APPDATA");
    if (!base) base = getenv("USERPROFILE");
    if (!base) base = ".";
    snprintf(buf, n, "%s\\firefliesChicultureAutoWorker.json", base);
#else
    const char *base = getenv("HOME");
    if (!base) base = ".";
    snprintf(buf, n, "%s/.firefliesChicultureAutoWorker.json", base);
#endif
}

static void session_from_array(cJSON *arr, session_t *out) {
    session_free(out);
    if (!arr || !cJSON_IsArray(arr)) return;

    int n = cJSON_GetArraySize(arr);
    if (n <= 0) return;

    out->cookies = malloc(sizeof(char *) * (size_t)n);
    out->count   = 0;
    for (int i = 0; i < n; i++) {
        cJSON *item = cJSON_GetArrayItem(arr, i);
        if (cJSON_IsString(item) && item->valuestring[0])
            out->cookies[out->count++] = strdup(item->valuestring);
    }
    if (out->count == 0) { free(out->cookies); out->cookies = NULL; }
}

void config_load(session_t *user, session_t *admin) {
    char path[1024];
    config_path(path, sizeof(path));

    FILE *f = fopen(path, "rb");
    if (!f) return;

    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return; }

    char *buf = malloc((size_t)sz + 1);
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[rd] = '\0';

    cJSON *json = cJSON_Parse(buf);
    free(buf);
    if (!json) return;

    session_from_array(cJSON_GetObjectItem(json, "userCookies"),  user);
    session_from_array(cJSON_GetObjectItem(json, "adminCookies"), admin);
    cJSON_Delete(json);
}

void config_save(const session_t *user, const session_t *admin) {
    char path[1024];
    config_path(path, sizeof(path));

    cJSON *json = cJSON_CreateObject();
    cJSON_AddItemToObject(json, "userCookies",
        cJSON_CreateStringArray((const char *const *)user->cookies, user->count));
    cJSON_AddItemToObject(json, "adminCookies",
        cJSON_CreateStringArray((const char *const *)admin->cookies, admin->count));

    char *text = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);
    if (!text) return;

    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite(text, 1, strlen(text), f);
        fclose(f);
    }
    free(text);
}
