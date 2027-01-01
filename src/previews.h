#pragma once

/* Link readers fetch HTML without running the Wasm app. Only the configured
 * public video APIs can supply card data. No cookies, tokens or redirects. */
static char preview_peer[ORIGIN_SIZE], preview_iv[ORIGIN_SIZE];

struct preview {
    char title[700], summary[1400], image[ORIGIN_SIZE + 512];
    int seconds;
};

static cJSON *preview_video(const char *origin, const char *id) {
    char url[ORIGIN_SIZE + 80];
    snprintf(url, sizeof url, "%s/api/v1/videos/%s", origin, id);
    struct response_buffer buf = {.body = malloc(FEED_LIMIT), .capacity = FEED_LIMIT};
    CURL *curl = curl_easy_init();
    cJSON *video = NULL;
    if (curl && buf.body) {
        curl_easy_setopt(curl, CURLOPT_URL, url);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect_response);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buf);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 1500L);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 4000L);
        long status = 0;
        if (curl_easy_perform(curl) == CURLE_OK)
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
        if (status == 200)
            video = cJSON_ParseWithLength(buf.body, buf.len);
    }
    curl_easy_cleanup(curl);
    free(buf.body);
    return video;
}

/* Collapse whitespace and truncate at a word boundary, preserving UTF-8.
 * Callers reserve four bytes per character plus room for an ellipsis. */
static void preview_text(char *out, const char *text, size_t limit) {
    size_t remaining = strlen(text), count = 0;
    char *start = out, *space = NULL;
    while (remaining) {
        if ((unsigned char)*text <= 32) {
            if (out != start && out[-1] != ' ') {
                space = out;
                *out++ = ' ';
                count++;
            }
            text++;
            remaining--;
            continue;
        }
        if (count++ >= limit) {
            if (space && out - space < 48)
                out = space;
            strcpy(out, "…");
            return;
        }
        size_t n = fio_string_utf8_valid_code_point(text, remaining);
        if (!n)
            break;
        memcpy(out, text, n);
        out += n;
        text += n;
        remaining -= n;
    }
    if (out > start && out[-1] == ' ')
        out--;
    *out = 0;
}

static int make_preview(struct preview *card, cJSON *video, int iv, const char *id) {
    if (strcmp(feed_field(video, iv ? "videoId" : "uuid"), id) ||
        cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(video, "nsfw")) ||
        cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(video, "private")) ||
        cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(video, "isFamilyFriendly")) ||
        cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(video, "isListed")))
        return 0;
    cJSON *privacy = cJSON_GetObjectItemCaseSensitive(video, "privacy");
    if (privacy && cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(privacy, "id")) != 1)
        return 0;

    preview_text(card->title, feed_field(video, iv ? "title" : "name"), 160);
    if (!*card->title)
        return 0;
    cJSON *channel = cJSON_GetObjectItemCaseSensitive(video, "channel");
    char author[260], description[900], runtime[40] = "";
    preview_text(author, iv ? feed_field(video, "author") : feed_field(channel, "displayName"), 60);
    preview_text(description, feed_field(video, "description"), 210);
    if (!*description && !iv && use_maven_art(id, feed_field(video, "previewPath")) &&
        !strcmp(card->title, "Project Maven: Inside the Pentagon's Secret AI Program"))
        strcpy(description, "A look inside Project Maven, the Pentagon’s artificial intelligence program.");
    cJSON *duration = cJSON_GetObjectItemCaseSensitive(video, iv ? "lengthSeconds" : "duration");
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(video, iv ? "liveNow" : "isLive")))
        strcpy(runtime, " · Live");
    else if (cJSON_IsNumber(duration) && duration->valueint > 0) {
        int n = card->seconds = duration->valueint;
        if (n >= 3600)
            snprintf(runtime, sizeof runtime, " · %d:%02d:%02d", n / 3600, n / 60 % 60, n % 60);
        else
            snprintf(runtime, sizeof runtime, " · %d:%02d", n / 60, n % 60);
    }
    snprintf(card->summary, sizeof card->summary, "%s%s%s%s",
             *author ? author : (iv ? "Invidious" : "PeerTube"), runtime,
             *description ? " — " : " · ", *description ? description : "Watch on OpenTube");

    if (iv)
        snprintf(card->image, sizeof card->image, "%s/vi/%s/maxres.jpg", preview_iv, id);
    else {
        const char *path = feed_field(video, "previewPath");
        if (!*path)
            path = feed_field(video, "thumbnailPath");
        if (use_maven_art(id, path))
            strcpy(card->image, "/maven.webp");
        else if (path[0] == '/' && path[1] != '/' && strlen(path) < 512 &&
                 !strstr(path, "..") && !path[strspn(path, "/abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")])
            snprintf(card->image, sizeof card->image, "%s%s", preview_peer, path);
    }
    return 1;
}

/* Cache only the projected public fields. Always leave workers available
 * for config and account requests when upstream instances are slow. */
static int get_preview(const char *key, int iv, struct preview *card) {
    static struct {
        char key[37];
        time_t expires;
        struct preview card;
    } cache[64];
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static unsigned next, active;
    pthread_mutex_lock(&lock);
    time_t now = time(NULL);
    for (unsigned i = 0; i < 64; i++) {
        if (cache[i].expires > now && !strcmp(cache[i].key, key)) {
            *card = cache[i].card;
            pthread_mutex_unlock(&lock);
            return 1;
        }
    }
    if (active >= 2 || (iv && !*preview_iv)) {
        pthread_mutex_unlock(&lock);
        return 0;
    }
    active++;
    pthread_mutex_unlock(&lock);

    const char *id = iv ? key + 3 : key;
    cJSON *video = preview_video(iv ? preview_iv : preview_peer, id);
    int ok = video && make_preview(card, video, iv, id);
    cJSON_Delete(video);
    pthread_mutex_lock(&lock);
    active--;
    if (ok) {
        unsigned i = next++ % 64;
        strcpy(cache[i].key, key);
        cache[i].expires = now + 300;
        cache[i].card = *card;
    }
    pthread_mutex_unlock(&lock);
    return ok;
}

static void post_error(fio_http_s *h, int status) {
    fio_http_status_set(h, status);
    fio_http_write(h, .buf = "Post unavailable", .len = 16, .finish = 1);
}

static void serve_post(fio_http_s *h, fio_str_info_s path) {
    if (!exact(fio_http_method(h), "GET") && !exact(fio_http_method(h), "HEAD"))
        return post_error(h, 405);
    char key[37] = {0};
    size_t len = path.len - 6;
    if (len != 36 && len != 14)
        return post_error(h, 404);
    memcpy(key, path.buf + 6, len);
    int iv = len == 14 && !strncmp(key, "iv:", 3) &&
             strspn(key + 3, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == 11;
    if (!iv && !valid_uuid(key))
        return post_error(h, 404);

    struct preview card = {0};
    int found = get_preview(key, iv, &card);
    fio_http_response_header_set(h, FIO_STR_INFO1("cache-control"),
                                 FIO_STR_INFO1(found ? "public, max-age=60" : "no-store"));
    if (!memcmp(path.buf, "/card/", 6)) {
        /* The share dialog shows the same text and warms the public card cache. */
        cJSON *summary = cJSON_CreateString(found ? card.summary : "");
        char *json = cJSON_PrintUnformatted(summary);
        fio_http_response_header_set(h, FIO_STR_INFO1("content-type"), FIO_STR_INFO1("application/json"));
        if (json)
            fio_http_write(h, .buf = json, .len = strlen(json), .copy = 1, .finish = 1);
        else
            post_error(h, 503);
        cJSON_free(json);
        cJSON_Delete(summary);
        return;
    }

    char origin[ORIGIN_SIZE];
    if (*app_origin)
        strcpy(origin, app_origin);
    else {
        fio_str_info_s host = fio_http_request_header(h, FIO_STR_INFO1("host"), 0);
        char url[ORIGIN_SIZE];
        if (!host.len || host.len >= sizeof url - 7)
            return post_error(h, 400);
        snprintf(url, sizeof url, "http://%.*s", (int)host.len, host.buf);
        if (!parse_instance(origin, url))
            return post_error(h, 400);
    }

    char *shell = fio_bstr_readfile(NULL, "public/index.html", 0, 0);
    const char marker[] = "<title>OpenTube</title>";
    char *pos = shell ? strstr(shell, marker) : NULL;
    if (!pos) {
        fio_bstr_free(shell);
        return post_error(h, 503);
    }
    if (!found) {
        strcpy(card.title, "OpenTube post");
        strcpy(card.summary, "Open this video on OpenTube.");
    }
    if (!*card.image)
        strcpy(card.image, "/icon-512.png");

    char *title = fio_bstr_write_html_escape(NULL, card.title, strlen(card.title));
    char *summary = fio_bstr_write_html_escape(NULL, card.summary, strlen(card.summary));
    char image[ORIGIN_SIZE + 512];
    snprintf(image, sizeof image, "%s%s", *card.image == '/' ? origin : "", card.image);
    *pos = 0;
    char *html = fio_bstr_printf(NULL,
        "%s<title>%s · OpenTube</title>\n"
        "<link rel=\"canonical\" href=\"%s/post/%s\">\n"
        "<meta name=\"description\" content=\"%s\">\n"
        "<meta property=\"og:site_name\" content=\"OpenTube\">\n"
        "<meta property=\"og:type\" content=\"video.other\">\n"
        "<meta property=\"og:url\" content=\"%s/post/%s\">\n"
        "<meta property=\"og:title\" content=\"%s\">\n"
        "<meta property=\"og:description\" content=\"%s\">\n"
        "<meta property=\"og:image\" content=\"%s\">\n"
        "<meta property=\"og:image:alt\" content=\"%s\">\n"
        "<meta name=\"twitter:card\" content=\"summary_large_image\">\n"
        "<meta name=\"twitter:title\" content=\"%s\">\n"
        "<meta name=\"twitter:description\" content=\"%s\">\n"
        "<meta name=\"twitter:image\" content=\"%s\">\n"
        "<meta name=\"twitter:image:alt\" content=\"%s\">\n",
        shell, title, origin, key, summary, origin, key, title, summary, image, title,
        title, summary, image, title);
    if (card.seconds)
        html = fio_bstr_printf(html, "<meta property=\"video:duration\" content=\"%d\">\n", card.seconds);
    const char *rest = pos + sizeof marker - 1;
    html = fio_bstr_write(html, rest, strlen(rest));
    fio_http_response_header_set(h, FIO_STR_INFO1("content-type"), FIO_STR_INFO1("text/html; charset=utf-8"));
    fio_http_write(h, .buf = html, .len = fio_bstr_len(html), .copy = 1, .finish = 1);
    fio_bstr_free(html);
    fio_bstr_free(title);
    fio_bstr_free(summary);
    fio_bstr_free(shell);
}
