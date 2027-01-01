/* facil.io 0.8 (C STL) serves the browser application from public/. */
#define FIO_NO_TLS
#define FIO_HTTP
#include "fio-stl.h"
#include "instance.h"
#include "subscriptions.h"
#include "imports.h"
#include "previews.h"

static fio_io_async_s workers = FIO_IO_ASYN_INIT;

static char config[2 * ORIGIN_SIZE + 64];

/* Read only public origins, without executing any .env contents. */
static int read_origin(const char *name, char *origin, int optional) {
    size_t key_len = strlen(name);
    const char *override = getenv(name);
    if (override)
        return (optional && !*override) || parse_instance(origin, override) != NULL;

    FILE *env = fopen(".env", "r");
    if (!env)
        return optional;

    char *line = NULL;
    size_t size = 0;
    int valid = optional;
    while (getline(&line, &size, env) >= 0) {
        char *key = line + strspn(line, " \t");
        if (!strncmp(key, "export ", 7))
            key += 7 + strspn(key + 7, " \t");
        if (strncmp(key, name, key_len))
            continue;
        char *eq = key + key_len + strspn(key + key_len, " \t");
        if (*eq != '=')
            continue;
        valid = 0;
        char *value = eq + 1 + strspn(eq + 1, " \t");
        value[strcspn(value, "\r\n")] = 0;
        char quote = *value == '"' || *value == 39 ? *value++ : 0;
        char *end = quote ? strchr(value, quote) : value + strcspn(value, " \t");
        if (!end)
            break;
        char *rest = end + (quote != 0);
        rest += strspn(rest, " \t");
        if (*rest && *rest != '#')
            break;
        *end = 0;
        valid = (optional && !*value) || parse_instance(origin, value) != NULL;
        break;
    }
    free(line);
    fclose(env);
    return valid;
}

static void on_http(fio_http_s *h) {
    fio_str_info_s path = fio_http_path(h);
    if (path.len >= 6 && (!memcmp(path.buf, "/post/", 6) || !memcmp(path.buf, "/card/", 6))) {
        serve_post(h, path);
        return;
    }
    if (exact(path, "/imports") || exact(path, "/auth/login") || exact(path, "/auth/logout")) {
        serve_import(h);
        return;
    }
    if (path.len == 14 && !memcmp(path.buf, "/subscriptions", 14)) {
        serve_subscriptions(h);
        return;
    }
    if (path.len == 7 && !memcmp(path.buf, "/config", 7)) {
        fio_http_response_header_set(h, FIO_STR_INFO1("content-type"), FIO_STR_INFO1("application/json"));
        fio_http_response_header_set(h, FIO_STR_INFO1("cache-control"), FIO_STR_INFO1("no-store"));
        fio_http_write(h, .buf = config, .len = strlen(config), .finish = 1);
        return;
    }
    fio_http_status_set(h, 404);
    fio_http_write(h, .buf = "Not found", .len = 9, .finish = 1);
}

int main(int argc, char **argv) {
    char origin[ORIGIN_SIZE] = {0}, invidious[ORIGIN_SIZE] = {0};
    if (!read_origin("PEERTUBE_URL", origin, 0)) {
        fprintf(stderr, "Set PEERTUBE_URL to a valid PeerTube origin in .env or the environment.\n");
        return 1;
    }
    if (!read_origin("INVIDIOUS_URL", invidious, 1)) {
        fprintf(stderr, "Invalid INVIDIOUS_URL. Starting with PeerTube only.\n");
        invidious[0] = 0;
    }
    if (!read_origin("OPENTUBE_ORIGIN", app_origin, 1) || strncmp(app_origin, "https://", 8) ||
        strncmp(origin, "https://", 8))
        app_origin[0] = 0;
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
        return 1;
    strcpy(preview_peer, origin);
    strcpy(preview_iv, invidious);
    fio_io_async_attach(&workers, 4);
    /* parse_instance restricts origins to characters safe in JSON strings. */
    snprintf(config, sizeof config, "{\"peertube\":\"%s\",\"invidious\":\"%s\"%s}", origin, invidious,
             *app_origin ? ",\"imports\":true" : "");
    const char *address = argc > 1 ? argv[1] : "127.0.0.1:8881";
    fio_http_mimetype_register("wasm", 4, FIO_STR_INFO1("application/wasm"));
    if (!fio_http_listen(address, .on_http = on_http, .queue = &workers,
                        .public_folder = FIO_STR_INFO1("public")))
        return 1;
    fprintf(stderr, "OpenTube listening at http://%s\n", address);
    if (!strncmp(invidious, "https://", 8)) {
        strcpy(feed_origin, invidious);
        start_subscriptions();
    }
    fio_io_start(0);
    return 0;
}
