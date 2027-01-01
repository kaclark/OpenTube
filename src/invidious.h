#pragma once
#include "cJSON.h"
#include "instance.h"
#include <stdio.h>
#include <time.h>

/* Keep provider-specific data out of the shared post renderer. The iv: prefix
 * separates YouTube video and channel identifiers from PeerTube identifiers. */
static char iv_origin[ORIGIN_SIZE], iv_default[ORIGIN_SIZE];
static const char *iv_host;

static int iv_key(const char *key) {
    if (strncmp(key, "iv:", 3))
        return 0;
    size_t len = strlen(key + 3);
    return len > 0 && len <= 64 &&
           len == strspn(key + 3, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-");
}

static int is_iv(Json *item) { return iv_key(str(item, "uuid")); }

static void iv_request(const char *path, int type, int id) {
    size_t size = strlen(iv_origin) + strlen(path) + 10;
    char *url = malloc(size);
    snprintf(url, size, "%s/api/v1/%s", iv_origin, path);
    request(url, type, id);
    free(url);
}

static Json *iv_video(Json *src) {
    const char *id = str(src, "videoId");
    const char *author = str(src, "authorId");
    char key[72], author_key[72], path[96], date[32] = "";
    if (strlen(id) != 11 || !*str(src, "title") || strlen(author) > 64 ||
        cJSON_IsFalse(get(src, "isFamilyFriendly")))
        return NULL;
    snprintf(key, sizeof key, "iv:%s", id);
    snprintf(author_key, sizeof author_key, "iv:%s", author);
    if (!iv_key(key) || (*author && !iv_key(author_key)))
        return NULL;

    Json *v = cJSON_CreateObject();
    cJSON_AddStringToObject(v, "uuid", key);
    cJSON_AddStringToObject(v, "name", str(src, "title"));
    cJSON_AddNumberToObject(v, "duration", num(src, "lengthSeconds"));
    cJSON_AddBoolToObject(v, "isLive", cJSON_IsTrue(get(src, "liveNow")));
    if (cJSON_IsNumber(get(src, "viewCount")))
        cJSON_AddNumberToObject(v, "views", num(src, "viewCount"));
    if (cJSON_IsNumber(get(src, "likeCount")))
        cJSON_AddNumberToObject(v, "likes", num(src, "likeCount"));
    if (cJSON_IsNumber(get(src, "commentCount")))
        cJSON_AddNumberToObject(v, "comments", num(src, "commentCount"));
    time_t published = num(src, "published");
    if (published > 0)
        strftime(date, sizeof date, "%Y-%m-%dT%H:%M:%SZ", gmtime(&published));
    cJSON_AddStringToObject(v, "publishedAt", date);
    cJSON_AddStringToObject(v, "publishedText", str(src, "publishedText"));

    /* Use the instance's thumbnail proxy, including for absolute upstream URLs. */
    snprintf(path, sizeof path, "/vi/%s/maxres.jpg", id);
    cJSON_AddStringToObject(v, "previewPath", path);
    Json *channel = cJSON_AddObjectToObject(v, "channel");
    cJSON_AddStringToObject(channel, "uuid", *author ? author_key : key);
    cJSON_AddStringToObject(channel, "displayName", *str(src, "author") ? str(src, "author") : "Invidious");
    cJSON_AddStringToObject(channel, "name", author);
    return v;
}

static int iv_duplicate(Json *items, Json *video) {
    Json *other;
    cJSON_ArrayForEach(other, items) {
        if (same(str(video, "uuid"), str(other, "uuid")))
            return 1;
        if (is_iv(other) == is_iv(video))
            continue;
        int a = num(other, "duration"), b = num(video, "duration");
        if (a > 0 && b > 0 && abs(a-b) <= 2 && same(str(other, "name"), str(video, "name")))
            return 1;
    }
    return 0;
}
