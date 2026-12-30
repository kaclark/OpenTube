#pragma once

/* Authentication and the media directory stay on the host worker. */
#define SESSION_COOKIE "__Host-opentube"

static int session_token(fio_str_info_s value) {
    if (value.len != 64 || !value.buf)
        return 0;
    for (size_t i = 0; i < value.len; i++)
        if (!isdigit((unsigned char)value.buf[i]) && !(value.buf[i] >= 'a' && value.buf[i] <= 'f'))
            return 0;
    return 1;
}

static void set_session(fio_http_s *h, const char *token) {
    char cookie[192];
    snprintf(cookie, sizeof cookie, SESSION_COOKIE "=%s; Path=/; Secure; HttpOnly; SameSite=Strict; Max-Age=%d",
             token, *token ? 43200 : 0);
    fio_http_response_header_set(h, FIO_STR_INFO1("set-cookie"), FIO_STR_INFO1(cookie));
}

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
    if (!exact(fio_http_request_header(h, FIO_STR_INFO1("origin"), 0), app_origin))
        return import_reply(h, 403, "{}");
    int login = exact(fio_http_path(h), "/auth/login");
    int logout = exact(fio_http_path(h), "/auth/logout");
    size_t n = fio_http_body_length(h);
    if (!n || n > (login ? 2048 : 11))
        return import_reply(h, 400, "{}");
    fio_str_info_s body = fio_http_body_read(h, n);
    if (body.len != n || (logout && !exact(body, "logout")))
        return import_reply(h, 400, "{}");

    char header[100] = "Content-Type: application/json";
    if (!login) {
        if (!logout && !(exact(body, "session") || exact(body, "status") || n == 11))
            return import_reply(h, 400, "{}");
        for (size_t i = 0; i < n; i++)
            if (!isalnum((unsigned char)body.buf[i]) && body.buf[i] != '_' && body.buf[i] != '-')
                return import_reply(h, 400, "{}");
        fio_str_info_s cookie = fio_http_cookie(h, SESSION_COOKIE, sizeof(SESSION_COOKIE) - 1);
        if (!session_token(cookie)) {
            if (logout) {
                set_session(h, "");
                return import_reply(h, 200, "{}");
            }
            if (exact(body, "session"))
                return import_reply(h, 200, "{\"state\":\"guest\"}");
            return import_reply(h, 401, "{}");
        }
        snprintf(header, sizeof header, "X-OpenTube-Session: %.64s", cookie.buf);
    }

    CURL *curl = curl_easy_init();
    struct curl_slist *headers = curl_slist_append(NULL, header);
    char reply[1024] = {0};
    struct response_buffer buf = {.body = reply, .capacity = sizeof reply - 1};
    long status = 0;
    if (curl && headers) {
        curl_easy_setopt(curl, CURLOPT_UNIX_SOCKET_PATH, "private/import.sock");
        curl_easy_setopt(curl, CURLOPT_PROXY, "");
        curl_easy_setopt(curl, CURLOPT_URL, login ? "http://localhost/auth/login" :
                         logout ? "http://localhost/auth/logout" : "http://localhost/imports");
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
    if (login) {
        if (status == 200 && session_token(FIO_STR_INFO2(reply, buf.len))) {
            set_session(h, reply);
            return import_reply(h, 200, "{}");
        }
        return import_reply(h, status >= 400 && status < 500 ? (int)status : 503, "{}");
    }
    if (logout || status == 401)
        set_session(h, "");
    if (status >= 200 && status < 500 && buf.len)
        import_reply(h, (int)status, reply);
    else
        import_reply(h, 503, "{}");
}
