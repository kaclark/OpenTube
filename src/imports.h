#pragma once

/* The host worker owns the media directory and uploader. This container
 * can only send a fixed operation and a bearer token over its private socket. */
static char app_origin[ORIGIN_SIZE];

static int exact(fio_str_info_s s, const char *value) {
    return s.len == strlen(value) && s.buf && !memcmp(s.buf, value, s.len);
}

static void import_reply(fio_http_s *h, int code, const char *body) {
    fio_http_status_set(h, code);
    fio_http_response_header_set(h, FIO_STR_INFO1("content-type"), FIO_STR_INFO1("application/json"));
    fio_http_response_header_set(h, FIO_STR_INFO1("cache-control"), FIO_STR_INFO1("no-store"));
    fio_http_write(h, .buf = (char *)body, .len = strlen(body), .copy = 1, .finish = 1);
}

static void serve_import(fio_http_s *h) {
    if (!*app_origin)
        return import_reply(h, 404, "{}");
    if (!exact(fio_http_method(h), "POST"))
        return import_reply(h, 405, "{}");
    fio_str_info_s auth = fio_http_request_header(h, FIO_STR_INFO1("authorization"), 0);
    if (auth.len < 8 || auth.len > 4096 || memcmp(auth.buf, "Bearer ", 7))
        return import_reply(h, 401, "{}");
    for (size_t i = 7; i < auth.len; i++)
        if (!isalnum((unsigned char)auth.buf[i]) && !strchr("-._~+/=", auth.buf[i]))
            return import_reply(h, 401, "{}");
    if (!exact(fio_http_request_header(h, FIO_STR_INFO1("origin"), 0), app_origin))
        return import_reply(h, 403, "{}");
    size_t n = fio_http_body_length(h);
    if (!n || n > 11)
        return import_reply(h, 400, "{}");
    fio_str_info_s body = fio_http_body_read(h, n);
    if (body.len != n || !(exact(body, "session") || exact(body, "status") || n == 11))
        return import_reply(h, 400, "{}");
    for (size_t i = 0; i < n; i++)
        if (!isalnum((unsigned char)body.buf[i]) && body.buf[i] != '_' && body.buf[i] != '-')
            return import_reply(h, 400, "{}");

    char header[4120];
    snprintf(header, sizeof header, "Authorization: %.*s", (int)auth.len, auth.buf);
    CURL *curl = curl_easy_init();
    struct curl_slist *headers = curl_slist_append(NULL, header);
    char reply[1024] = {0};
    struct response_buffer buf = {.body = reply, .capacity = sizeof reply - 1};
    long status = 0;
    if (curl && headers) {
        curl_easy_setopt(curl, CURLOPT_UNIX_SOCKET_PATH, "private/import.sock");
        curl_easy_setopt(curl, CURLOPT_PROXY, "");
        curl_easy_setopt(curl, CURLOPT_URL, "http://localhost/imports");
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.buf);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)n);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect_response);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buf);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 5500L);
        if (curl_easy_perform(curl) == CURLE_OK)
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    }
    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);
    if (status >= 200 && status < 500 && buf.len)
        import_reply(h, (int)status, reply);
    else
        import_reply(h, 503, "{}");
}
