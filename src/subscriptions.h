#pragma once

#include "cJSON.h"
#include <sys/stat.h>
#include <time.h>
#include <curl/curl.h>
#include <pthread.h>

#define FEED_CREDENTIAL "private/.invidious-feed.json"
#define FEED_INTERVAL 300
#define FEED_LIMIT (2 * 1024 * 1024)

static char feed_origin[ORIGIN_SIZE];
static char *feed_snapshot;
static pthread_mutex_t feed_lock = PTHREAD_MUTEX_INITIALIZER;
static ino_t active_file;

static ino_t credential_id(void) {
    struct stat st;
    if (lstat(FEED_CREDENTIAL, &st) || !S_ISREG(st.st_mode) || (st.st_mode & 077) ||
        st.st_uid != geteuid() || st.st_size <= 0 || st.st_size > 8192)
        return 0;
    return st.st_ino;
}

static const char *feed_field(cJSON *obj, const char *name) {
    char *s = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(obj, name));
    return s ? s : "";
}

/* The account owner explicitly authorized only the feed on this origin.
 * A changed instance or a client-selected URL must never receive this token. */
static char *authorization(void) {
    FILE *file = fopen(FEED_CREDENTIAL, "r");
    if (!file)
        return NULL;
    char buf[8193];
    size_t n = fread(buf, 1, sizeof buf - 1, file);
    fclose(file);
    buf[n] = 0;
    cJSON *saved = cJSON_Parse(buf);
    cJSON *token = cJSON_GetObjectItemCaseSensitive(saved, "token");
    cJSON *scopes = cJSON_GetObjectItemCaseSensitive(token, "scopes");
    char *scope = cJSON_GetStringValue(cJSON_GetArrayItem(scopes, 0));
    char *header = NULL;
    if (!strcmp(feed_field(saved, "origin"), feed_origin) && !strncmp(feed_origin, "https://", 8) &&
        cJSON_IsArray(scopes) && cJSON_GetArraySize(scopes) == 1 && scope && !strcmp(scope, "GET:feed") &&
        *feed_field(token, "session") && *feed_field(token, "signature")) {
        char *raw = cJSON_PrintUnformatted(token);
        if (raw && strlen(raw) <= 2048) {
            header = malloc(24 + strlen(raw) * 3);
            if (header) {
                strcpy(header, "Authorization: Bearer ");
                char *out = header + strlen(header);
                for (const unsigned char *p = (unsigned char *)raw; *p; p++)
                    out += sprintf(out, "%%%02X", *p);
            }
        }
        cJSON_free(raw);
    }
    cJSON_Delete(saved);
    return header;
}

/* Never relay upstream JSON, error messages, notifications or user state. */
static char *project_videos(cJSON *response) {
    cJSON *videos = cJSON_GetObjectItemCaseSensitive(response, "videos");
    if (!cJSON_IsArray(videos))
        return NULL;
    const char *fields[] = {"videoId", "title", "author", "authorId", "lengthSeconds",
                            "published", "viewCount", "liveNow", NULL};
    cJSON *out = cJSON_CreateArray(), *v;
    cJSON_ArrayForEach(v, videos) {
        if (cJSON_GetArraySize(out) >= 30)
            break;
        if (strlen(feed_field(v, "videoId")) != 11 || !*feed_field(v, "title") ||
            cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(v, "isListed")) ||
            cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(v, "private")) ||
            cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(v, "isFamilyFriendly")))
            continue;
        cJSON *row = cJSON_CreateObject();
        for (int i = 0; fields[i]; i++) {
            cJSON *value = cJSON_GetObjectItemCaseSensitive(v, fields[i]);
            if (cJSON_IsString(value) || cJSON_IsNumber(value) || cJSON_IsBool(value))
                cJSON_AddItemToObject(row, fields[i], cJSON_Duplicate(value, 0));
        }
        cJSON_AddItemToArray(out, row);
    }
    char *result = cJSON_PrintUnformatted(out);
    cJSON_Delete(out);
    return result;
}

struct response_buffer {
    char *body;
    size_t len;
};

static size_t collect_response(char *data, size_t size, size_t count, void *arg) {
    struct response_buffer *buf = arg;
    size_t n = size * count;
    if (n > FEED_LIMIT - buf->len)
        return 0;
    memcpy(buf->body + buf->len, data, n);
    buf->len += n;
    return n;
}

/* Only the fixed, verified HTTPS origin receives the credential. No redirects. */
static char *fetch_subscriptions(char *header) {
    char url[ORIGIN_SIZE + 80];
    snprintf(url, sizeof url, "%s/api/v1/auth/feed?max_results=30&page=1", feed_origin);
    struct response_buffer buf = {.body = malloc(FEED_LIMIT)};
    CURL *curl = curl_easy_init();
    struct curl_slist *headers = curl_slist_append(NULL, header);
    char *out = NULL;
    if (buf.body && curl && headers) {
        curl_easy_setopt(curl, CURLOPT_URL, url);
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect_response);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buf);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 8L);
        CURLcode code = curl_easy_perform(curl);
        long status = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
        if (code == CURLE_OK && status == 200) {
            cJSON *response = cJSON_ParseWithLength(buf.body, buf.len);
            out = project_videos(response);
            cJSON_Delete(response);
        }
        if (!out)
            fprintf(stderr, "Subscription feed unavailable (HTTP %ld). Check authorization.\n", status);
    }
    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);
    free(buf.body);
    return out;
}

static void *refresh_subscriptions(void *unused) {
    (void)unused;
    time_t next = 0;
    ino_t last_file = 0;
    for (;;) {
        ino_t file = credential_id();
        if (file != last_file || (file && time(NULL) >= next)) {
            last_file = file;
            char *header = file ? authorization() : NULL;
            char *result = header ? fetch_subscriptions(header) : NULL;
            if (file && !header)
                fprintf(stderr, "Subscription token or origin mismatch. Reconnect the feed.\n");
            free(header);
            next = time(NULL) + (result ? FEED_INTERVAL : 60);
            pthread_mutex_lock(&feed_lock);
            cJSON_free(feed_snapshot);
            feed_snapshot = result;
            active_file = file;
            pthread_mutex_unlock(&feed_lock);
        }
        sleep(5);
    }
    return NULL;
}

static void start_subscriptions(void) {
    pthread_t worker;
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK ||
        pthread_create(&worker, NULL, refresh_subscriptions, NULL) != 0) {
        fprintf(stderr, "Could not start subscription refresh.\n");
        return;
    }
    pthread_detach(worker);
}

static void serve_subscriptions(fio_http_s *h) {
    fio_http_response_header_set(h, FIO_STR_INFO1("content-type"), FIO_STR_INFO1("application/json"));
    fio_http_response_header_set(h, FIO_STR_INFO1("cache-control"), FIO_STR_INFO1("no-store"));
    pthread_mutex_lock(&feed_lock);
    char *body = feed_snapshot && active_file == credential_id() ? feed_snapshot : "[]";
    fio_http_write(h, .buf = body, .len = strlen(body), .copy = 1, .finish = 1);
    pthread_mutex_unlock(&feed_lock);
}
