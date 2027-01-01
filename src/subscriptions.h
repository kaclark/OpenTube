#pragma once

#include "cJSON.h"
#include <sys/stat.h>
#include <time.h>
#include <curl/curl.h>
#include <pthread.h>

#define FEED_CREDENTIAL "private/.invidious-feed.json"
#define FEED_INTERVAL (3 * 24 * 60 * 60)
#define FEED_STALE_LIMIT (7 * 24 * 60 * 60)
#define FEED_CACHE "feed-cache/videos.json"
#define FEED_PAGES 50
#define FEED_LIMIT (2 * 1024 * 1024)

static char feed_origin[ORIGIN_SIZE];
static char *feed_snapshot;
static pthread_mutex_t feed_lock = PTHREAD_MUTEX_INITIALIZER;
static ino_t active_file;
static time_t feed_updated;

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
static int project_videos(cJSON *response, cJSON *out, cJSON *seen) {
    cJSON *videos = cJSON_GetObjectItemCaseSensitive(response, "videos");
    if (!cJSON_IsArray(videos))
        return -1;
    int added = 0;
    const char *fields[] = {"videoId", "title", "author", "authorId", "lengthSeconds",
                            "published", "viewCount", "liveNow", NULL};
    cJSON *v;
    cJSON_ArrayForEach(v, videos) {
        const char *id = feed_field(v, "videoId");
        if (strlen(id) != 11 || cJSON_GetObjectItemCaseSensitive(seen, id))
            continue;
        cJSON_AddTrueToObject(seen, id);
        added++;
        if (!*feed_field(v, "title") ||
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
    /* Some entries are returned separately as notifications. Never publish
     * those entries or mistake a short page for the end of the feed. */
    return added || cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(response, "notifications")) > 0;
}

struct response_buffer {
    char *body;
    size_t len, capacity;
};

static size_t collect_response(char *data, size_t size, size_t count, void *arg) {
    struct response_buffer *buf = arg;
    size_t n = size * count;
    if (n > buf->capacity - buf->len)
        return 0;
    memcpy(buf->body + buf->len, data, n);
    buf->len += n;
    return n;
}

/* Only the fixed, verified HTTPS origin receives the credential. No redirects. */
static char *fetch_subscriptions(char *header, int *denied) {
    struct response_buffer buf = {.body = malloc(FEED_LIMIT), .capacity = FEED_LIMIT};
    CURL *curl = curl_easy_init();
    struct curl_slist *headers = curl_slist_append(NULL, header);
    cJSON *rows = cJSON_CreateArray(), *seen = cJSON_CreateObject();
    char *out = NULL;
    if (buf.body && curl && headers && rows && seen) {
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect_response);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buf);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 8L);
        for (int page = 1; page <= FEED_PAGES; page++) {
            char url[ORIGIN_SIZE + 80];
            snprintf(url, sizeof url, "%s/api/v1/auth/feed?max_results=100&page=%d", feed_origin, page);
            curl_easy_setopt(curl, CURLOPT_URL, url);
            buf.len = 0;
            long status = 0;
            if (curl_easy_perform(curl) == CURLE_OK)
                curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
            if (status != 200) {
                *denied = status == 401 || status == 403;
                fprintf(stderr, "Subscription feed unavailable (HTTP %ld).\n", status);
                break;
            }
            cJSON *response = cJSON_ParseWithLength(buf.body, buf.len);
            int more = project_videos(response, rows, seen);
            cJSON_Delete(response);
            if (more < 0)
                break;
            if (!more || page == FEED_PAGES) {
                out = cJSON_PrintUnformatted(rows);
                break;
            }
        }
    }
    cJSON_Delete(rows);
    cJSON_Delete(seen);
    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);
    free(buf.body);
    return out;
}

/* Bind the projected snapshot to the instance and this credential file.
 * Replacing or disconnecting the feed invalidates the old cache. */
static int cache_key(char *key, size_t size, ino_t file) {
    struct stat st;
    if (lstat(FEED_CREDENTIAL, &st) || file != st.st_ino)
        return 0;
    snprintf(key, size, "%s/%llu-%lld-%ld", feed_origin, (unsigned long long)file,
             (long long)st.st_mtim.tv_sec, st.st_mtim.tv_nsec);
    return 1;
}

static void save_feed(ino_t file, time_t updated, const char *rows) {
    char key[ORIGIN_SIZE + 80], path[] = FEED_CACHE ".XXXXXX";
    if (!cache_key(key, sizeof key, file))
        return;
    int fd = mkstemp(path);
    FILE *stream = fd < 0 ? NULL : fdopen(fd, "w");
    if (stream) {
        int ok = fprintf(stream, "{\"source\":\"%s\",\"updated\":%lld,\"videos\":%s}\n",
                         key, (long long)updated, rows) > 0;
        if (!fclose(stream) && ok && !rename(path, FEED_CACHE))
            return;
    } else if (fd >= 0)
        close(fd);
    if (fd >= 0)
        unlink(path);
    fprintf(stderr, "Cannot save subscription cache. Check feed-cache permissions.\n");
}

static char *load_feed(ino_t file, time_t *updated) {
    char key[ORIGIN_SIZE + 80];
    struct stat st;
    if (!cache_key(key, sizeof key, file) || lstat(FEED_CACHE, &st) || !S_ISREG(st.st_mode) ||
        st.st_uid != geteuid() || (st.st_mode & 077) || st.st_size > 8 * FEED_LIMIT)
        return NULL;
    char *raw = fio_bstr_readfile(NULL, FEED_CACHE, 0, 0);
    cJSON *data = raw ? cJSON_Parse(raw) : NULL;
    fio_bstr_free(raw);
    cJSON *rows = cJSON_GetObjectItemCaseSensitive(data, "videos");
    double saved = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(data, "updated"));
    time_t now = time(NULL);
    char *result = NULL;
    if (!strcmp(feed_field(data, "source"), key) && cJSON_IsArray(rows) &&
        saved <= now && saved > now - FEED_STALE_LIMIT) {
        result = cJSON_PrintUnformatted(rows);
        *updated = (time_t)saved;
    }
    cJSON_Delete(data);
    return result;
}

static void publish_feed(ino_t file, time_t updated, char *rows) {
    pthread_mutex_lock(&feed_lock);
    cJSON_free(feed_snapshot);
    feed_snapshot = rows;
    active_file = file;
    feed_updated = updated;
    pthread_mutex_unlock(&feed_lock);
}

static void *refresh_subscriptions(void *unused) {
    (void)unused;
    time_t next = 0;
    ino_t last_file = 0;
    for (;;) {
        ino_t file = credential_id();
        if (file != last_file || (file && time(NULL) >= next)) {
            char *header = file ? authorization() : NULL;
            time_t now = time(NULL);
            if (!header) {
                publish_feed(0, 0, NULL);
                unlink(FEED_CACHE);
                next = now + FEED_INTERVAL;
            } else {
                if (file != last_file) {
                    time_t updated = 0;
                    char *saved = load_feed(file, &updated);
                    publish_feed(file, updated, saved);
                    next = saved ? updated + FEED_INTERVAL : 0;
                }
                if (now >= next) {
                    int denied = 0;
                    char *rows = fetch_subscriptions(header, &denied);
                    now = time(NULL);
                    if (file != credential_id())
                        cJSON_free(rows);
                    else if (rows) {
                        save_feed(file, now, rows);
                        publish_feed(file, now, rows);
                    } else if (denied) {
                        unlink(FEED_CACHE);
                        publish_feed(0, 0, NULL);
                    }
                    /* A first connection with no usable data may retry sooner. */
                    next = now + (feed_snapshot || denied ? FEED_INTERVAL : 600);
                }
            }
            free(header);
            last_file = file;
        }
        sleep(5);
    }
    return NULL;
}

static void start_subscriptions(void) {
    pthread_t worker;
    if (pthread_create(&worker, NULL, refresh_subscriptions, NULL) != 0) {
        fprintf(stderr, "Could not start subscription refresh.\n");
        return;
    }
    pthread_detach(worker);
}

static void serve_subscriptions(fio_http_s *h) {
    fio_http_response_header_set(h, FIO_STR_INFO1("content-type"), FIO_STR_INFO1("application/json"));
    fio_http_response_header_set(h, FIO_STR_INFO1("cache-control"), FIO_STR_INFO1("no-store"));
    fio_str_info_s query = fio_http_query(h);
    pthread_mutex_lock(&feed_lock);
    int available = feed_snapshot && active_file == credential_id() && time(NULL) - feed_updated < FEED_STALE_LIMIT;
    char *body = available ? feed_snapshot : "[]";
    char *detail = NULL;
    if (query.len == 9 && !memcmp(query.buf, "view=feed", 9)) {
        detail = fio_bstr_printf(NULL, "{\"updated\":%lld,\"videos\":%s}",
                                 available ? (long long)feed_updated : 0LL, body);
        body = detail;
    }
    fio_http_write(h, .buf = body, .len = strlen(body), .copy = 1, .finish = 1);
    fio_bstr_free(detail);
    pthread_mutex_unlock(&feed_lock);
}
