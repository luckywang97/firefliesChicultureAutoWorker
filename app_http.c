#include "app.h"

#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
  #define strncasecmp _strnicmp
#endif

void curl_global_setup(void)    { curl_global_init(CURL_GLOBAL_DEFAULT); }
void curl_global_teardown(void) { curl_global_cleanup(); }

/* ---- write callback (response body) ---- */

typedef struct {
    char  *data;
    size_t size;
} write_buf_t;

static size_t write_cb(void *ptr, size_t size, size_t nmemb, void *ud) {
    size_t total = size * nmemb;
    write_buf_t *buf = (write_buf_t *)ud;
    char *tmp = realloc(buf->data, buf->size + total + 1);
    if (!tmp) return 0;
    buf->data = tmp;
    memcpy(buf->data + buf->size, ptr, total);
    buf->size += total;
    buf->data[buf->size] = '\0';
    return total;
}

/* ---- header callback (Set-Cookie extraction) ---- */

static size_t header_cb(char *buf, size_t size, size_t n, void *ud) {
    size_t total = size * n;
    http_result_t *r = (http_result_t *)ud;

    if (total > 11 && strncasecmp(buf, "set-cookie:", 11) == 0) {
        char *val = buf + 11;
        while (*val == ' ') val++;

        char *end = val;
        while (*end && *end != ';' && *end != '\r' && *end != '\n') end++;
        int len = (int)(end - val);
        if (len > 0) {
            char *cookie = malloc((size_t)len + 1);
            memcpy(cookie, val, (size_t)len);
            cookie[len] = '\0';

            r->cookies = realloc(r->cookies,
                                 sizeof(char *) * (size_t)(r->cookie_count + 1));
            r->cookies[r->cookie_count++] = cookie;
        }
    }
    return total;
}

/* ---- browser-mimicking headers ---- */

static struct curl_slist *browser_headers(const char *referer, int has_body) {
    struct curl_slist *h = NULL;
    h = curl_slist_append(h, "Accept: application/json, text/plain, */*");
    h = curl_slist_append(h, "Accept-Language: en-US,en;q=0.9,zh-TW;q=0.8,zh;q=0.7");
    h = curl_slist_append(h,
        "User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
        "AppleWebKit/537.36 (KHTML, like Gecko) "
        "Chrome/146.0.0.0 Safari/537.36");
    h = curl_slist_append(h, "Origin: https://fireflies.chiculture.org.hk");

    h = curl_slist_append(h,
        "Sec-CH-UA: \"Chromium\";v=\"146\", \"Google Chrome\";v=\"146\", "
        "\"Not_A Brand\";v=\"99\"");
    h = curl_slist_append(h, "Sec-CH-UA-Mobile: ?0");
    h = curl_slist_append(h, "Sec-CH-UA-Platform: \"Windows\"");
    h = curl_slist_append(h, "Sec-Fetch-Dest: empty");
    h = curl_slist_append(h, "Sec-Fetch-Mode: cors");
    h = curl_slist_append(h, "Sec-Fetch-Site: same-origin");

    char ref_hdr[2048];
    snprintf(ref_hdr, sizeof(ref_hdr), "Referer: %s",
             (referer && referer[0]) ? referer
                                     : "https://fireflies.chiculture.org.hk/");
    h = curl_slist_append(h, ref_hdr);

    if (has_body)
        h = curl_slist_append(h, "Content-Type: application/json;charset=UTF-8");

    return h;
}

/* ---- cookie string builder ---- */

static char *join_cookies(const session_t *s) {
    size_t len = 0;
    for (int i = 0; i < s->count; i++)
        len += strlen(s->cookies[i]) + 2;

    char *cs = malloc(len + 1);
    cs[0] = '\0';
    for (int i = 0; i < s->count; i++) {
        if (i > 0) strcat(cs, "; ");
        strcat(cs, s->cookies[i]);
    }
    return cs;
}

void session_free(session_t *s) {
    if (!s || !s->cookies) return;
    for (int i = 0; i < s->count; i++) free(s->cookies[i]);
    free(s->cookies);
    s->cookies = NULL;
    s->count   = 0;
}

/* ---- public API ---- */

http_result_t *app_do_request(const char *method, const char *url,
                              const char *referer, const session_t *sess,
                              const char *body, unsigned flags) {
    http_result_t *result = calloc(1, sizeof(*result));

    CURL *curl = curl_easy_init();
    if (!curl) {
        result->error = strdup("Failed to init curl");
        return result;
    }

    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, FLAG_HAS(flags, REQ_FOLLOW) ? 1L : 0L);
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);

    if (strcmp(method, "POST") == 0) {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        if (body)
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body);
        else
            curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, 0L);
    }

    struct curl_slist *hdrs = browser_headers(referer, body != NULL);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);

    if (sess && sess->count > 0) {
        char *cs = join_cookies(sess);
        curl_easy_setopt(curl, CURLOPT_COOKIE, cs);
        free(cs);
    }

    write_buf_t wbuf = {NULL, 0};
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &wbuf);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, header_cb);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, result);

    CURLcode res = curl_easy_perform(curl);

    if (res != CURLE_OK) {
        result->error = strdup(curl_easy_strerror(res));
        free(wbuf.data);
    } else {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &result->status_code);
        result->body     = wbuf.data;
        result->body_len = wbuf.size;
    }

    curl_slist_free_all(hdrs);
    curl_easy_cleanup(curl);
    return result;
}

int http_result_ok(http_result_t *r, char **err_out) {
    if (r->error) {
        char buf[256];
        snprintf(buf, sizeof(buf), "Request failed: %s", r->error);
        *err_out = strdup(buf);
        http_result_free(r);
        return 0;
    }
    if (r->status_code < 200 || r->status_code >= 400) {
        char buf[64];
        snprintf(buf, sizeof(buf), "HTTP %ld", r->status_code);
        *err_out = strdup(buf);
        http_result_free(r);
        return 0;
    }
    return 1;
}

void http_result_free(http_result_t *r) {
    if (!r) return;
    free(r->body);
    free(r->error);
    for (int i = 0; i < r->cookie_count; i++)
        free(r->cookies[i]);
    free(r->cookies);
    free(r);
}
