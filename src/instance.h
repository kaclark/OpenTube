#pragma once

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define ORIGIN_SIZE 320

/* Accept the public instance origin or its v1 API base. No credentials,
 * query strings or fragments can be exposed through the config endpoint. */
static const char *parse_instance(char origin[ORIGIN_SIZE], const char *value) {
    size_t prefix = !strncmp(value, "https://", 8) ? 8 : !strncmp(value, "http://", 7) ? 7 : 0;
    if (!prefix)
        return NULL;
    const char *host = value + prefix;
    const char *path = host + strcspn(host, "/");
    size_t size = (size_t)(path - value);
    if (size >= ORIGIN_SIZE || path == host ||
        (*path && strcmp(path, "/") && strcmp(path, "/api/v1") && strcmp(path, "/api/v1/")))
        return NULL;

    const char *port;
    if (*host == '[') {
        port = host + 1 + strspn(host + 1, "0123456789abcdefABCDEF:.");
        if (*port != ']' || port == host + 1)
            return NULL;
        port++;
    } else {
        port = host + strspn(host, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.-");
        if (port == host || *host == '.' || port[-1] == '.')
            return NULL;
    }
    if (port != path) {
        if (*port != ':' || port + 1 == path || port + 1 + strspn(port + 1, "0123456789") != path)
            return NULL;
        long number = strtol(port + 1, NULL, 10);
        if (number < 1 || number > 65535)
            return NULL;
    }
    for (size_t i = 0; i < size; ++i)
        origin[i] = (char)tolower((unsigned char)value[i]);
    origin[size] = 0;
    return origin + prefix;
}
