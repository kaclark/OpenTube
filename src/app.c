#include "browser.h"
#include "cJSON.h"
#include "instance.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define LINK_SIZE (ORIGIN_SIZE + 256)
#define ICON(id) "<svg aria-hidden=true><use href='#" id "'/></svg>"
#define EXTERNAL " target='_blank' rel='noopener noreferrer'"
#define same(a, b) (strcmp((a), (b)) == 0)
#define PAGE_SIZE 20
#define get cJSON_GetObjectItemCaseSensitive

typedef cJSON Json;
enum Page {
    LATEST,
    TRENDING,
    FOLLOWING,
    EXPLORE,
    POPULAR,
    LIVE,
    CHANNELS,
    BOOKMARKS,
    LIKES,
    HISTORY,
    SUB_FEED,
    SUB_CHANNELS,
    SEARCH,
    CHANNEL,
    POST
};
enum Request { FEED, SUGGEST, COUNT, COMMENTS, PLAY, CONFIG, IV_FEED, IV_FALLBACK, IV_COMMENTS, SUBSCRIPTIONS, CARD, CATALOG_LIST };
enum Source { PEER = 1, IV = 2, SHARED = 4, CATALOG = 8 };
static const char *paths[] = {"latest",   "trending",  "following", "explore", "popular", "live",
                              "channels", "bookmarks", "likes",     "history", "subscriptions",
                              "subscription-channels", "search", "channel", "post"};
static const char *titles[] = {"Home",         "Home",    "Home",     "Explore",
                               "Explore",      "Explore", "Channels", "Bookmarks",
                               "Liked videos", "History", "Subscriptions",
                               "Subscriptions", "Search", "Channel", "Post"};
static enum Page page;
static Json *items, *channels, *library;
static int serial, card_id, comments_id, play_id, channel_total = -1, video_total = -1;
static int pending, failed, playing, next_sources, peer_offset, iv_page;
static int offline, import_enabled, import_owner;
static Json *peer_batch, *iv_batch;
static Json *shared_rows, *shared_cursor;
static time_t shared_updated;
static char *channel_cursor;
static void receive_shared(void);

/* Each source has a stable follow key, a public slug and an independently loaded snapshot.
 * Whole-channel snapshots share the upstream channel key with posts in Latest. */
typedef struct {
    const char *slug, *name, *uuid, *initials, *playlist;
    Json *channel, *batch;
} Catalog;
static Catalog catalogs[] = {
    {"centre-place-lectures", "Centre Place", "iv:centre-place-lectures", "CP", "PLEnqfPnCRxLKqM_A7vmYc9xZ2xZcg-itw", NULL, NULL},
    {"esoterica", "ESOTERICA", "iv:UCoydhtfFSk1fZXNRnkGnneQ", "E", NULL, NULL, NULL},
    {"religion-for-breakfast", "ReligionForBreakfast", "iv:UCct9aR7HC79Cv2g-9oDOTLw", "RB", NULL, NULL, NULL},
    {"lets-talk-religion", "Let's Talk Religion", "iv:UC9dRb4fbJQIbQ3KHJZF_z0g", "LR", NULL, NULL, NULL},
};
enum { CATALOG_COUNT = sizeof catalogs / sizeof *catalogs };
_Static_assert(CATALOG_COUNT <= 28, "Source bitmask limit exceeded");
static char term[512];
static char instance[ORIGIN_SIZE];
static const char *instance_host;
static char storage_key[ORIGIN_SIZE + 16];

static void start_app(Json *config);

static void api_request(const char *path, int type, int id) {
    char url[ORIGIN_SIZE + 2064];
    snprintf(url, sizeof url, "%s/api/v1/%s", instance, path);
    request(url, type, id);
}

static const char *str(Json *o, const char *key) {
    const char *s = cJSON_GetStringValue(get(o, key));
    return s ? s : "";
}

static int num(Json *o, const char *key) {
    Json *n = get(o, key);
    return cJSON_IsNumber(n) ? n->valueint : 0;
}

#include "invidious.h"

/* Build HTML fragments with explicit escaping of all externally supplied text. */
static char *out;
static size_t used, capacity;
static void reserve(size_t extra) {
    if (capacity > used + extra)
        return;
    capacity = (used + extra + 1024) * 2;
    out = realloc(out, capacity);
    if (!out)
        abort();
}

static void add(const char *s) {
    size_t n = strlen(s);
    reserve(n);
    memcpy(out + used, s, n + 1);
    used += n;
}

static void fmt(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void fmt(const char *format, ...) {
    va_list ap;
    va_start(ap, format);
    int n = vsnprintf(NULL, 0, format, ap);
    va_end(ap);
    if (n <= 0)
        return;
    reserve(n);
    va_start(ap, format);
    vsnprintf(out + used, n + 1, format, ap);
    va_end(ap);
    used += n;
}

static void escape(const char *s) {
    for (; *s; s++) {
        switch (*s) {
        case '<':
            add("&lt;");
            break;
        case '>':
            add("&gt;");
            break;
        case '&':
            add("&amp;");
            break;
        case '"':
            add("&quot;");
            break;
        case 39:
            add("&#39;");
            break;
        default:
            reserve(1);
            out[used++] = *s;
            out[used] = 0;
        }
    }
}

static void flush(const char *id) {
    html(id, used ? out : "");
    used = 0;
}

static void encode(char *dest, const char *s) {
    for (; *s; s++) {
        unsigned char ch = *s;
        if (isalnum(ch) || strchr("-._~", ch))
            *dest++ = ch;
        else
            dest += sprintf(dest, "%%%02X", ch);
    }
    *dest = 0;
}

static void handle(char *dest, size_t len, Json *channel) {
    const char *host = str(channel, "host");
    if (!*host || same(host, instance_host))
        snprintf(dest, len, "%s", str(channel, "name"));
    else
        snprintf(dest, len, "%s@%s", str(channel, "name"), host);
}

static int in_library(void) { return page >= BOOKMARKS && page <= HISTORY; }
static Json *list(enum Page key) { return get(library, paths[key]); }

static int index_of(enum Page key, Json *entry) {
    Json *item;
    int index = 0;
    cJSON_ArrayForEach(item, list(key)) {
        if (key == FOLLOWING && !is_iv(item) && !is_iv(entry)) {
            if (num(item, "id") == num(entry, "id"))
                return index;
        } else if (same(str(item, "uuid"), str(entry, "uuid")))
            return index;
        index++;
    }
    return -1;
}

static void persist(void) {
    char *data = cJSON_PrintUnformatted(library);
    if (!data || !save_local(storage_key, data))
        toast("Browser storage unavailable. Changes are temporary.");
    free(data);
}

static void toggle(enum Page key, Json *entry) {
    Json *array = list(key);
    int old = index_of(key, entry);
    if (old >= 0)
        cJSON_DeleteItemFromArray(array, old);
    if (old < 0 || key == HISTORY) {
        cJSON_InsertItemInArray(array, 0, cJSON_Duplicate(entry, 1));
        if (key == HISTORY && cJSON_GetArraySize(array) > 100)
            cJSON_DeleteItemFromArray(array, 100);
    }
    persist();
}

static Catalog *catalog_for(const char *value) {
    for (int i = 0; i < CATALOG_COUNT; i++)
        if (same(value, catalogs[i].uuid) || same(value, catalogs[i].slug))
            return &catalogs[i];
    return NULL;
}

static void avatar(Json *channel) {
    Catalog *catalog = catalog_for(str(channel, "uuid"));
    Json *pic = cJSON_GetArrayItem(get(channel, "avatars"), 0);
    const char *url = str(pic, "fileUrl");
    if (!strncmp(url, "https://", 8)) {
        add("<img class=avatar alt='' src='");
        escape(url);
        add("'>");
    } else if (catalog) {
        fmt("<span class='avatar %s'>%s</span>", catalog->slug, catalog->initials);
    } else if (same(str(channel, "name"), "root_channel")) {
        add("<span class='avatar root'></span>");
    } else {
        const char *name = str(channel, "displayName");
        char initial[] = {isalpha((unsigned char)*name) ? toupper(*name) : '@', 0};
        add("<span class=avatar>");
        escape(initial);
        add("</span>");
    }
}

static void channel_link(Json *channel, int pic) {
    char name[512], value[1536];
    Catalog *catalog = catalog_for(str(channel, "uuid"));
    if (catalog)
        snprintf(name, sizeof name, "%s", catalog->slug);
    else if (is_iv(channel))
        snprintf(name, sizeof name, "%s", str(channel, "uuid"));
    else
        handle(name, sizeof name, channel);
    encode(value, name);
    fmt("<a href='#channel/%s' class='%s' aria-label='View channel ", value, pic ? "photo" : "name");
    escape(str(channel, "displayName"));
    add("'>");
    if (pic)
        avatar(channel);
    else
        escape(str(channel, "displayName"));
    add("</a>");
}

static void follow_button(Json *channel) {
    int followed = index_of(FOLLOWING, channel) >= 0;
    char id[72];
    if (is_iv(channel))
        snprintf(id, sizeof id, "%s", str(channel, "uuid"));
    else
        snprintf(id, sizeof id, "%d", num(channel, "id"));
    fmt("<button data-action=follow data-value='%s' aria-pressed='%s' class='pill%s'>%s</button>",
        id, followed ? "true" : "false", followed ? " selected" : "",
        followed ? "Following" : "Follow");
}

static void person(Json *channel, int full) {
    fmt("<div class='person%s'>", full ? " channel-row" : "");
    channel_link(channel, 1);
    add("<div class=identity>");
    channel_link(channel, 0);
    add("<small>");
    Catalog *catalog = catalog_for(str(channel, "uuid"));
    if (catalog) {
        if (page == CHANNEL && full && items) {
            if (catalog->playlist)
                fmt("<a class=blue href='%s/playlist?list=%s'" EXTERNAL ">Lectures · ", iv_origin, catalog->playlist);
            else
                fmt("<a class=blue href='%s/channel/%s'" EXTERNAL ">", iv_origin, catalog->uuid + 3);
            fmt("%d videos " ICON("external") "</a>", cJSON_GetArraySize(items));
        } else
            add(catalog->playlist ? "Lectures · Invidious" : "Uploads · Invidious");
    } else if (is_iv(channel))
        add("Invidious");
    else {
        add("@");
        escape(str(channel, "name"));
    }
    add("</small></div>");
    follow_button(channel);
    add("</div>");
}

static void sidebar(void) {
    if (channel_total >= 0 && video_total >= 0) {
        fmt("<b>%d</b> video%s<span>·</span><b>%d</b> channel%s", video_total,
            video_total == 1 ? "" : "s", channel_total, channel_total == 1 ? "" : "s");
        flush("totals");
    }
    Json *channel;
    cJSON_ArrayForEach(channel, channels) person(channel, 0);
    if (iv_host)
        for (int i = 0; i < CATALOG_COUNT; i++)
            person(catalogs[i].channel, 0);
    flush("suggestions");
}

static void age(const char *date) {
    double seconds = elapsed_ms(date) / 1000;
    add("<time title='");
    escape(date);
    add("'>");
    if (!(seconds >= 60))
        add("now");
    else if (seconds < 3600)
        fmt("%dm", (int)(seconds / 60));
    else if (seconds < 86400)
        fmt("%dh", (int)(seconds / 3600));
    else if (seconds < 604800)
        fmt("%dd", (int)(seconds / 86400));
    else {
        char day[11] = {0};
        strncpy(day, date, 10);
        escape(day);
    }
    add("</time>");
}

static void actions(Json *video, int i) {
    int liked = index_of(LIKES, video) >= 0;
    int saved = index_of(BOOKMARKS, video) >= 0;
    fmt("<button data-action=comments data-value=%d aria-label='Comments' title='Comments'>" ICON("comment"), i);
    if (get(video, "comments"))
        fmt("%d", num(video, "comments"));
    fmt("</button><button data-action=like data-value=%d class='like%s' aria-pressed='%s' "
        "aria-label='Like' title='Like on this device'>" ICON("heart"),
        i, liked ? " selected" : "", liked ? "true" : "false");
    if (get(video, "likes") || liked)
        fmt("%d", num(video, "likes") + liked);
    add("</button>");
    if (get(video, "views")) {
        int views = num(video, "views");
        fmt("<span title='%d views' aria-label='%d views'>" ICON("views"), views, views);
        if (views >= 1000000) fmt("%.1fM", views / 1000000.0);
        else if (views >= 10000) fmt("%dK", views / 1000);
        else fmt("%d", views);
        add("</span>");
    }
    fmt("<button data-action=save data-value=%d class='save%s' aria-pressed='%s' "
        "aria-label='Bookmark' title='Bookmark'>" ICON("bookmark") "</button>",
        i, saved ? " selected" : "", saved ? "true" : "false");
    if (import_owner && is_iv(video))
        fmt("<button data-action=import data-value=%d aria-label='Download and publish on PeerTube' "
            "title='Download and publish on PeerTube'>" ICON("install") "</button>", i);
    fmt("<button data-action=share data-value=%d aria-label='Share' title='Share'>" ICON(
            "share") "</button>",
        i);
}

static void thumbnail(Json *v) {
    const char *image = str(v, "previewPath");
    if (!*image)
        image = str(v, "thumbnailPath");
    add("<img alt='' loading=lazy src='");
    /* Use the local illustration only while this specific blank preview is current. */
    if (use_maven_art(str(v, "uuid"), image))
        add("/maven.webp");
    else if (*image == '/') {
        add(is_iv(v) ? iv_origin : instance);
        escape(image);
    } else
        add("/night.svg");
    add("'>");
}

static void poster(Json *v, int i) {
    fmt("<button data-action=play data-value=%d aria-label='Play ", i);
    escape(str(v, "name"));
    add("'>");
    thumbnail(v);
    add("<span class=play>" ICON("play") "</span>");
    int seconds = num(v, "duration");
    if (!seconds && !cJSON_IsTrue(get(v, "isLive"))) {
        add("</button>");
        return;
    }
    add("<span class=duration>");
    if (cJSON_IsTrue(get(v, "isLive")))
        add("LIVE");
    else {
        if (seconds >= 3600)
            fmt("%d:", seconds / 3600);
        fmt("%02d:%02d", seconds / 60 % 60, seconds % 60);
    }
    add("</span></button>");
}

static void post(Json *v, int i) {
    Json *ch = get(v, "channel");
    add(catalog_for(str(ch, "uuid")) ? "<article class='post catalog-post'>" : "<article class=post>");
    channel_link(ch, 1);
    add("<div><div class=byline>");
    channel_link(ch, 0);
    if (is_iv(v))
        add("<span class=source>Invidious</span>");
    else {
        add("<span class=handle>@");
        escape(str(ch, "name"));
        add("</span>");
    }
    add("<span>·</span>");
    add("<a class=permalink aria-label='Open post' href='/post/");
    escape(str(v, "uuid"));
    add("'>");
    if (*str(v, "publishedAt"))
        age(str(v, "publishedAt"));
    else if (*str(v, "publishedText"))
        escape(str(v, "publishedText"));
    else
        add("Post");
    add("</a>");
    fmt("<button class=round data-action=more data-value=%d aria-label='More options'>" ICON(
            "more") "</button></div><button class=title data-action=play data-value=%d>",
        i, i);
    escape(str(v, "name"));
    fmt("</button><div class=media id=media%d>", i);
    poster(v, i);
    fmt("</div><div class=actions id=actions%d>", i);
    actions(v, i);
    add("</div></div></article>");
}

static void empty_state(void) {
    add("<div class=status>");
    switch (page) {
    case FOLLOWING:
        add("<h2>No videos from your channels yet</h2>"
            "<a class=pill href='#channels'>Browse channels</a>");
        break;
    case BOOKMARKS:
        add("<h2>No bookmarks yet</h2>Use the bookmark icon to save a video here.");
        break;
    case LIKES:
        add("<h2>No liked videos yet</h2>Tap the heart on a video to add it here.");
        break;
    case HISTORY:
        add("<h2>No watch history yet</h2>Videos you play will appear here.");
        break;
    case SEARCH:
        add("<h2>No matching videos</h2>Try a different search on this instance.");
        break;
    case CHANNELS:
        add("No channels to show.");
        break;
    case LIVE:
        add("No live streams right now.");
        break;
    case CHANNEL:
    case POST:
        if ((iv_key(term) || catalog_for(term)) && !iv_host) {
            add("<h2>Invidious is turned off</h2><button class=pill data-action=source>Set up Invidious</button>");
            break;
        }
        if (page == CHANNEL) {
            add("No videos to show.");
            break;
        }
        add("<h2>Post unavailable</h2>This post may have been removed or made private."
            "<br><a class=pill href='#latest'>Back to Home</a>");
        break;
    default:
        add("No videos to show.");
    }
    add("</div>");
}

static int shared_enabled(void) {
    return iv_host && same(iv_origin, iv_default);
}

static void subscription_header(void) {
    int total = cJSON_GetArraySize(shared_rows);
    add("<div class=sub-info>");
    if (page == SUB_CHANNELS) {
        fmt("<h2>Following on this device · %d</h2>", cJSON_GetArraySize(list(FOLLOWING)));
        add("<a class=blue href='#following'>View following feed " ICON("arrow") "</a></div>");
        Json *channel;
        cJSON_ArrayForEach(channel, list(FOLLOWING)) person(channel, 1);
        if (!cJSON_GetArraySize(list(FOLLOWING)))
            add("<div class=sub-note>Follow a channel to add it here.</div>");
        add("<div class=sub-info>");
        fmt("<h2>Shared feed · %d channels</h2>", cJSON_GetArraySize(items));
    } else {
        add("<h2>Shared feed</h2>");
        if (total)
            fmt("<strong>%d videos</strong>", total);
    }
    if (!shared_enabled())
        add("<button class=blue data-action=source>Invidious settings</button>");
    else if (shared_updated) {
        char date[40] = "";
        strftime(date, sizeof date, "%b %e, %Y", gmtime(&shared_updated));
        fmt("<small>Updated %s · Refreshes every 3 days</small>", date);
    }
    add("</div>");
    if (page == SUB_CHANNELS && shared_enabled()) {
        add("<div class=sub-note>Channels with videos in the linked Invidious feed. "
            "Follow adds a channel to this browser. <a class=blue" EXTERNAL " href='");
        add(iv_origin);
        add("/subscription_manager'>Manage Invidious subscriptions " ICON("external") "</a></div>");
    }
}

static void render(int start) {
    Json *v;
    int i = 0, shown = 0;
    if (!start)
        playing = -1;
    if (page == HISTORY && cJSON_GetArraySize(items))
        add("<button data-action=clear>Clear history</button>");
    if (page == FOLLOWING)
        add("<a href='#subscription-channels'>Subscriptions</a>");
    flush("tools");
    if (!start && (page == SUB_FEED || page == SUB_CHANNELS))
        subscription_header();
    if (!start && page == CHANNEL && items && items->child)
        person(get(items->child, "channel"), 1);
    cJSON_ArrayForEach(v, items) {
        int index = i++;
        if (!iv_host && is_iv(v))
            continue;
        if (page == FOLLOWING && index_of(FOLLOWING, get(v, "channel")) < 0)
            continue;
        shown++;
        if (index < start)
            continue;
        if (page == CHANNELS || page == SUB_CHANNELS)
            person(v, 1);
        else
            post(v, index);
    }
    if (page == CHANNELS && iv_host && !start && !pending) {
        for (int k = 0; k < CATALOG_COUNT; k++)
            person(catalogs[k].channel, 1);
        shown += CATALOG_COUNT;
    }
    if (start) {
        if (used)
            append_html("entries", out);
        used = 0;
    } else
        flush("entries");
    if (pending)
        add("<div class=status>Loading…</div>");
    else if (!shown && (page == SUB_FEED || page == SUB_CHANNELS)) {
        if (offline)
            add("<div class=status>Connect to see the shared feed.</div>");
        else if (!shared_enabled())
            add("<div class=status>The shared feed uses the server’s default Invidious instance.</div>");
        else
            add("<div class=status>No subscription videos available. <button class=retry data-action=retry>Try again</button></div>");
    } else if (offline && !shown && !in_library() && page != FOLLOWING)
        add("<div class=status><h2>Unavailable offline</h2>Try a saved post or a saved channel."
            "<br><a class=pill href='#bookmarks'>Bookmarks</a></div>");
    else if (failed) {
        const char *label = failed == IV ? "Invidious" : failed == PEER ? "PeerTube" :
                            !(failed & (IV | PEER)) ? "Channel catalog" : "Multiple sources";
        fmt("<div class=status>%s unavailable. <button class=retry data-action=retry>Try again</button></div>", label);
    } else if (!shown && !next_sources)
        empty_state();
    if (!offline && !pending && next_sources)
        add("<div class=status><button class=pill data-action=morepage>Load more</button></div>");
    else if (!offline && shown && !pending && !failed && (page <= FOLLOWING || page == SUB_FEED))
        add("<div class=caught>" ICON("check") "You’re all caught up</div>");
    flush("tail");
}

/* Keep a bounded first page for each public timeline. Never persist searches,
 * comments, player responses, or raw account data. Check both origins on read. */
static void save_snapshot(void) {
    if (offline || page > CHANNELS || page == FOLLOWING || page == LIVE || !items->child)
        return;
    char key[64];
    snprintf(key, sizeof key, "opentube.offline.v1:%s", paths[page]);
    Json *snapshot = cJSON_CreateObject();
    cJSON_AddStringToObject(snapshot, "peer", instance);
    cJSON_AddStringToObject(snapshot, "iv", iv_host ? iv_origin : "");
    Json *rows = cJSON_AddArrayToObject(snapshot, "rows"), *row;
    int count = 0;
    cJSON_ArrayForEach(row, items) {
        if (++count > 50)
            break;
        cJSON_AddItemReferenceToArray(rows, row);
    }
    char *text = cJSON_PrintUnformatted(snapshot);
    if (text && strlen(text) <= 256 * 1024)
        save_local(key, text);
    free(text);
    cJSON_Delete(snapshot);
}

static Json *read_snapshot(enum Page source) {
    char key[64];
    snprintf(key, sizeof key, "opentube.offline.v1:%s", paths[source]);
    char *text = load_local(key);
    if (!text)
        return NULL;
    Json *snapshot = cJSON_Parse(text), *rows = NULL;
    free(text);
    if (same(str(snapshot, "peer"), instance) && same(str(snapshot, "iv"), iv_host ? iv_origin : "") &&
        cJSON_IsArray(get(snapshot, "rows")))
        rows = cJSON_DetachItemFromObjectCaseSensitive(snapshot, "rows");
    cJSON_Delete(snapshot);
    return rows;
}

static Json *saved_post(void) {
    Json *result = cJSON_CreateArray();
    enum Page sources[] = {BOOKMARKS, HISTORY, LIKES, LATEST, TRENDING, EXPLORE, POPULAR};
    for (size_t i = 0; i < sizeof sources / sizeof *sources && !result->child; i++) {
        enum Page key = sources[i];
        Json *rows = key >= BOOKMARKS ? list(key) : read_snapshot(key), *row;
        cJSON_ArrayForEach(row, rows) {
            if (same(str(row, "uuid"), term)) {
                cJSON_AddItemToArray(result, cJSON_Duplicate(row, 1));
                break;
            }
        }
        if (key < BOOKMARKS)
            cJSON_Delete(rows);
    }
    return result;
}

static void load_page(void) {
    char query[1536], url[2048];
    encode(query, term);
    pending = next_sources;
    next_sources = failed = 0;
    serial++;
    for (int i = 0; i < CATALOG_COUNT; i++) {
        if (pending & (CATALOG << i)) {
            snprintf(url, sizeof url, "/%s.json", catalogs[i].slug);
            request(url, CATALOG_LIST + i, serial);
        }
    }
    if ((pending & SHARED) && !shared_rows)
        request("/subscriptions?view=feed", SUBSCRIPTIONS, serial);
    if (pending & IV) {
        if (page == POST || page == CHANNEL) {
            if (page == POST)
                snprintf(url, sizeof url, "videos/%s", term + 3);
            else if (channel_cursor) {
                char *path = malloc(128 + 3 * strlen(channel_cursor));
                int n = sprintf(path, "channels/%s/videos?continuation=", term + 3);
                encode(path + n, channel_cursor);
                iv_request(path, IV_FEED, serial);
                free(path);
            } else
                snprintf(url, sizeof url, "channels/%s/videos", term + 3);
        } else if (page == SEARCH)
            snprintf(url, sizeof url, "search?q=%s&type=video&page=%d", query, iv_page);
        else
            snprintf(url, sizeof url, "%s", page == TRENDING ? "trending" : "popular");
        if (!channel_cursor)
            iv_request(url, IV_FEED, serial);
    }
    if (pending & PEER) {
        if (page == POST)
            snprintf(url, sizeof url, "videos/%s", query);
        else if (page == CHANNELS)
            snprintf(url, sizeof url, "video-channels?start=%d&count=%d", peer_offset, PAGE_SIZE);
        else if (page == CHANNEL)
            snprintf(url, sizeof url, "video-channels/%s/videos?sort=-publishedAt&nsfw=false&start=%d&count=%d",
                     query, peer_offset, PAGE_SIZE);
        else if (page == SEARCH)
            snprintf(url, sizeof url, "search/videos?search=%s&nsfw=false&start=%d&count=%d",
                     query, peer_offset, PAGE_SIZE);
        else {
            const char *sort = page == TRENDING  ? "trending"
                               : page == EXPLORE ? "views"
                               : page == POPULAR ? "likes" : "publishedAt";
            snprintf(url, sizeof url, "videos?sort=-%s&nsfw=false&start=%d&count=%d%s", sort,
                     peer_offset, PAGE_SIZE, page == LIVE ? "&isLive=true" : "");
        }
        api_request(url, FEED, serial);
    }
    render(cJSON_GetArraySize(items));
    if ((pending & SHARED) && shared_rows)
        receive_shared();
}

static void open_page(void) {
    modal(NULL);
    serial++;
    play_id++;
    cJSON_Delete(items);
    items = NULL;
    cJSON_Delete(shared_rows);
    shared_rows = shared_cursor = NULL;
    shared_updated = 0;
    free(channel_cursor);
    channel_cursor = NULL;
    cJSON_Delete(peer_batch);
    cJSON_Delete(iv_batch);
    peer_batch = iv_batch = NULL;
    for (int i = 0; i < CATALOG_COUNT; i++) {
        cJSON_Delete(catalogs[i].batch);
        catalogs[i].batch = NULL;
    }
    Catalog *catalog = page == CHANNEL ? catalog_for(term) : NULL;
    pending = failed = next_sources = peer_offset = 0;
    iv_page = 1;
    html("feed", "<div id=entries></div><div id=tail></div>");
    char title[544];
    if (page == SEARCH)
        snprintf(title, sizeof title, "Results for “%s”", term);
    else if (catalog)
        snprintf(title, sizeof title, "%s%s", catalog->name, catalog->playlist ? " Lectures" : "");
    else if (page == CHANNEL && !iv_key(term))
        snprintf(title, sizeof title, "@%s", term);
    else
        snprintf(title, sizeof title, "%s", titles[page]);
    top_page(title, page == SEARCH ? term : "");
    if (page <= FOLLOWING)
        add("<a href='#latest'>Latest</a><a href='#trending'>Trending</a><a href='#following'>Following</a>");
    else if (page <= LIVE)
        add("<a href='#explore'>Most viewed</a><a href='#popular'>Most liked</a><a href='#live'>Live now</a>");
    else if (page == SUB_FEED || page == SUB_CHANNELS)
        add("<a href='#subscriptions'>Videos</a><a href='#subscription-channels'>Channels</a>");
    flush("tabs");
    highlight(".tabs a", paths[page]);
    highlight("nav a", paths[page <= FOLLOWING                ? LATEST
                             : page <= LIVE || page == SEARCH ? EXPLORE
                             : page == SUB_CHANNELS           ? SUB_FEED
                             : page == CHANNEL                ? CHANNELS
                                                              : page]);
    if (page == SUB_FEED || page == SUB_CHANNELS) {
        if (shared_enabled() && !offline) {
            next_sources = SHARED;
            load_page();
        } else
            render(0);
    } else if (in_library()) {
        items = cJSON_Duplicate(list(page), 1);
        render(0);
    } else if (page == FOLLOWING && !cJSON_GetArraySize(list(FOLLOWING)))
        render(0);
    else {
        next_sources = PEER;
        if (catalog)
            next_sources = iv_host ? CATALOG << (catalog - catalogs) : 0;
        else if ((page == POST || page == CHANNEL) && iv_key(term))
            next_sources = iv_host && (page != POST || strlen(term) == 14) ? IV : 0;
        else if (page == POST && !valid_uuid(term))
            next_sources = 0;
        else if (iv_host && (page <= EXPLORE || page == SEARCH))
            next_sources |= IV;
        if ((page == LATEST || page == FOLLOWING) && shared_enabled())
            next_sources |= SHARED;
        if (page == FOLLOWING && iv_host) {
            for (int i = 0; i < CATALOG_COUNT; i++)
                if (index_of(FOLLOWING, catalogs[i].channel) >= 0)
                    next_sources |= CATALOG << i;
        }
        if (offline) {
            next_sources &= ~(PEER | IV | SHARED);
            if (page <= CHANNELS)
                items = read_snapshot(page == FOLLOWING ? LATEST : page);
            else if (page == POST)
                items = saved_post();
            if (!next_sources) {
                render(0);
                return;
            }
            // Followed channel catalogs have their own offline copy.
            if (page == FOLLOWING && items) {
                Json *row = items->child;
                while (row) {
                    Json *next = row->next;
                    if (catalog_for(str(get(row, "channel"), "uuid")))
                        cJSON_Delete(cJSON_DetachItemViaPointer(items, row));
                    row = next;
                }
                peer_batch = items;
                items = NULL;
            }
        }
        load_page();
    }
}

static void route(const char *path) {
    size_t n = strcspn(path, "/");
    page = LATEST;
    term[0] = 0;
    for (int i = 0; i <= POST; i++) {
        if (strlen(paths[i]) != n || strncmp(paths[i], path, n))
            continue;
        if (i >= SEARCH) {
            if (!path[n] || !path[n + 1] || strlen(path + n + 1) >= sizeof term)
                break;
            strcpy(term, path + n + 1);
        }
        page = i;
        break;
    }
    open_page();
}

static void show(const char *title) {
    flush("content");
    modal(title);
}

static void watch_url(Json *v, char *url) {
    char id[192];
    snprintf(id, sizeof id, "%.63s", str(v, "uuid"));
    if (is_iv(v)) {
        snprintf(url, LINK_SIZE, "%s/watch?v=%s", iv_origin, id + 3);
        return;
    }
    snprintf(url, LINK_SIZE, "%s/videos/watch/", instance);
    encode(url + strlen(url), id);
}

static void remote_link(Json *v, const char *label) {
    char url[LINK_SIZE];
    watch_url(v, url);
    fmt("<a class=action href='%s'" EXTERNAL ">" ICON("external") "%s</a>", url, label);
}

static void playback(Json *details) {
    Json *v = cJSON_GetArrayItem(items, playing);
    if (!v)
        return;
    if (is_iv(v)) {
        fmt("<iframe title='Invidious video' allow='autoplay; fullscreen; picture-in-picture' "
            "allowfullscreen src='%s/embed/%s?autoplay=1&amp;local=true'></iframe>",
            iv_origin, str(v, "uuid") + 3);
        flush("stream");
        return;
    }
    /* Use native controls for complete files. Split audio/video and live
       streams need the instance's adaptive player. */
    const char *source = NULL;
    int best = 0;
    Json *file;
    cJSON_ArrayForEach(file, get(details, "files")) {
        const char *url = str(file, "fileUrl");
        int height = num(file, "height");
        if (cJSON_IsTrue(get(file, "hasAudio")) && cJSON_IsTrue(get(file, "hasVideo")) &&
            height > best && height <= 1080 && !strncmp(url, "https://", 8)) {
            source = url;
            best = height;
        }
    }
    if (source && !cJSON_IsTrue(get(v, "isLive"))) {
        fmt("<video controls autoplay playsinline data-value=%d src='", playing);
        escape(source);
        add("'></video>");
    } else {
        fmt("<iframe title='PeerTube video' allow='autoplay; fullscreen; picture-in-picture' "
            "allowfullscreen src='%s/videos/embed/", instance);
        char uuid[64], encoded[192];
        snprintf(uuid, sizeof uuid, "%.63s", str(v, "uuid"));
        encode(encoded, uuid);
        add(encoded);
        add("?autoplay=1&amp;p2p=0'></iframe>");
    }
    flush("stream");
}

static void video_request(Json *v, int i, int type) {
    if (offline) {
        toast(type == PLAY ? "Connect to the internet to play this video." : "Connect to read comments.");
        return;
    }
    char url[320], id[64], encoded[192];
    snprintf(id, sizeof id, "%.63s", str(v, "uuid"));
    encode(encoded, id);
    snprintf(url, sizeof url, "videos/%s%s", encoded,
             type == PLAY ? "" : "/comment-threads?count=20");
    if (type == COMMENTS) {
        add("<div id=comments>Loading comments…</div>");
        remote_link(v, is_iv(v) ? "Watch on Invidious" : "Join the conversation on PeerTube");
        show("Comments");
        if (is_iv(v)) {
            snprintf(url, sizeof url, "comments/%s", id + 3);
            iv_request(url, IV_COMMENTS, ++comments_id);
        } else
            api_request(url, COMMENTS, ++comments_id);
        return;
    }
    if (playing == i)
        return;
    char target[32];
    if (playing >= 0) {
        snprintf(target, sizeof target, "media%d", playing);
        poster(cJSON_GetArrayItem(items, playing), playing);
        flush(target);
    }
    playing = i;
    if (!cJSON_IsTrue(get(library, "paused")))
        toggle(HISTORY, v);
    snprintf(target, sizeof target, "media%d", i);
    /* Keep the theatre control and layout intact if native playback falls back to an embed. */
    html(target, "<div class=player><div id=stream><div class=status>Loading video…</div></div>"
                 "<button class=theatre-toggle data-action=theatre aria-keyshortcuts=T title='Theatre mode (T)'>"
                 "<span>" ICON("theatre") "Theatre mode</span>"
                 "<span>" ICON("close") "Exit theatre mode</span></button></div>");
    play_id++;
    if (is_iv(v))
        playback(NULL);
    else
        api_request(url, PLAY, play_id);
}

static void display_comments(Json *data, int iv) {
    if (!data)
        add("<p>Unable to load comments.</p>");
    else if (!data->child)
        add("<p>No comments yet.</p>");
    Json *comment;
    cJSON_ArrayForEach(comment, data) {
        add("<div class=comment><b>");
        escape(iv ? str(comment, "author") : str(get(comment, "account"), "displayName"));
        add("</b>");
        if (iv) {
            escape(str(comment, "content"));
            add("</div>");
            continue;
        }
        /* PeerTube returns HTML. Never insert markup from comments. */
        const char *text = str(comment, "text");
        while (*text) {
            if (*text == '<' && strchr(text, '>')) {
                text = strchr(text, '>') + 1;
                add(" ");
            } else if (!strncmp(text, "&amp;", 5)) {
                add("&amp;");
                text += 5;
            } else {
                char byte[] = {*text++, 0};
                escape(byte);
            }
        }
        add("</div>");
    }
    flush("comments");
}

/* Both providers use their own cursors. Complete a page before appending it
 * so response timing never changes the order or the indices of playing posts. */
static int in_snapshot(Json *video) {
    Catalog *catalog = catalog_for(str(get(video, "channel"), "uuid"));
    if (!catalog || !catalog->batch)
        return 0;
    Json *row;
    cJSON_ArrayForEach(row, catalog->batch)
        if (same(str(video, "uuid") + 3, str(row, "videoId")))
            return 1;
    return 0;
}

static void finish_batch(void) {
    if (pending)
        return;
    int start = cJSON_GetArraySize(items);
    if (!items)
        items = cJSON_CreateArray();
    int turn = PEER;
    while ((peer_batch && peer_batch->child) || (iv_batch && iv_batch->child)) {
        Json *p = peer_batch ? peer_batch->child : NULL;
        Json *i = iv_batch ? iv_batch->child : NULL;
        if (i && ((page == FOLLOWING && in_snapshot(i)) ||
                  iv_duplicate(peer_batch, i) || iv_duplicate(items, i))) {
            cJSON_DeleteItemFromArray(iv_batch, 0);
            continue;
        }
        int take_iv = !p;
        if (p && i) {
            if (page == LATEST || page == FOLLOWING)
                take_iv = strncmp(str(i, "publishedAt"), str(p, "publishedAt"), 19) > 0;
            else if (page == EXPLORE)
                take_iv = num(i, "views") > num(p, "views");
            else
                take_iv = turn == IV;
        }
        Json *next = cJSON_DetachItemFromArray(take_iv ? iv_batch : peer_batch, 0);
        cJSON_AddItemToArray(items, next);
        turn = take_iv ? PEER : IV;
    }
    cJSON_Delete(peer_batch);
    cJSON_Delete(iv_batch);
    peer_batch = iv_batch = NULL;
    /* Keep each snapshot in uploads order, independent of network completion order. */
    for (int k = 0; k < CATALOG_COUNT; k++) {
        Catalog *catalog = &catalogs[k];
        if (!catalog->batch)
            continue;
        Json *row;
        int position = 0;
        cJSON_ArrayForEach(row, catalog->batch) {
            Json *video = iv_video(row);
            if (!video)
                continue;
            position++;
            if (!*str(video, "publishedText")) {
                char label[32];
                snprintf(label, sizeof label, "%s %d", catalog->playlist ? "Lecture" : "Video", position);
                cJSON_ReplaceItemInObject(video, "publishedText", cJSON_CreateString(label));
            }
            cJSON_ReplaceItemInObject(video, "channel", cJSON_Duplicate(catalog->channel, 1));
            cJSON_AddItemToArray(items, video);
        }
        if (!position)
            failed |= CATALOG << k;
        cJSON_Delete(catalog->batch);
        catalog->batch = NULL;
    }
    if (!start)
        save_snapshot();
    render(start);
}

static void receive_iv(Json *response, int id, int type, int status) {
    Json *videos = page == CHANNEL ? get(response, "videos") : response;
    if (type == IV_FEED && page <= EXPLORE && status && status != 429 &&
        (!cJSON_IsArray(videos) || !videos->child)) {
        iv_request(page == TRENDING ? "popular" : "trending", IV_FALLBACK, id);
        return;
    }
    if (!cJSON_IsArray(videos)) {
        if (type != SUBSCRIPTIONS)
            failed |= IV;
    } else {
        if (!iv_batch)
            iv_batch = cJSON_CreateArray();
        Json *row;
        cJSON_ArrayForEach(row, videos) {
            Json *v = iv_video(row);
            if (!v)
                continue;
            int pos = 0;
            Json *other;
            cJSON_ArrayForEach(other, iv_batch) {
                if ((page == LATEST || page == FOLLOWING || page == SUB_FEED) &&
                    strcmp(str(v, "publishedAt"), str(other, "publishedAt")) > 0)
                    break;
                if (page == EXPLORE && num(v, "views") > num(other, "views"))
                    break;
                pos++;
            }
            cJSON_InsertItemInArray(iv_batch, pos, v);
        }
        if (page == CHANNEL && videos->child) {
            const char *cursor = str(response, "continuation");
            if (*cursor && strlen(cursor) <= 16384 && (!channel_cursor || !same(cursor, channel_cursor))) {
                free(channel_cursor);
                channel_cursor = malloc(strlen(cursor) + 1);
                strcpy(channel_cursor, cursor);
                next_sources |= IV;
            }
        }
        if (page == SEARCH && cJSON_GetArraySize(videos) >= PAGE_SIZE && iv_batch->child) {
            next_sources |= IV;
            iv_page++;
        }
    }
    pending &= ~(type == SUBSCRIPTIONS ? SHARED : IV);
    finish_batch();
}

/* Page through a single snapshot so a refresh cannot shift entries mid-scroll. */
static void receive_shared(void) {
    if (page == SUB_CHANNELS) {
        items = cJSON_CreateArray();
        Json *row;
        cJSON_ArrayForEach(row, shared_rows) {
            if (!*str(row, "authorId"))
                continue;
            Json *video = iv_video(row);
            if (!video)
                continue;
            Json *channel = cJSON_DetachItemFromObjectCaseSensitive(video, "channel"), *other;
            cJSON_Delete(video);
            cJSON_ArrayForEach(other, items)
                if (same(str(channel, "uuid"), str(other, "uuid")))
                    break;
            if (other)
                cJSON_Delete(channel);
            else
                cJSON_AddItemToArray(items, channel);
        }
        pending &= ~SHARED;
        render(0);
        return;
    }

    Json *batch = cJSON_CreateArray();
    int count = 0;
    while (shared_cursor && count < 30) {
        Json *row = shared_cursor;
        shared_cursor = row->next;
        if (page == FOLLOWING) {
            Json *video = iv_video(row), *channel = get(video, "channel");
            int include = channel && !catalog_for(str(channel, "uuid")) && index_of(FOLLOWING, channel) >= 0;
            cJSON_Delete(video);
            if (!include)
                continue;
        }
        cJSON_AddItemReferenceToArray(batch, row);
        count++;
    }
    if (shared_cursor)
        next_sources |= SHARED;
    receive_iv(batch, serial, SUBSCRIPTIONS, 200);
    cJSON_Delete(batch);
}

static void receive_post(Json *response, int status, int source) {
    pending = 0;
    int missing = status == 404 || status == 403 || status == 410;
    Json *video = source == IV ? iv_video(response) : cJSON_Duplicate(response, 1);
    if (!missing && !same(str(video, "uuid"), term))
        failed = source;
    if (!missing && !failed && !cJSON_IsTrue(get(video, "nsfw"))) {
        items = cJSON_CreateArray();
        cJSON_AddItemToArray(items, video);
    } else
        cJSON_Delete(video);
    render(0);
}

EMSCRIPTEN_KEEPALIVE
void received(int type, int id, const char *body, int status) {
    int is_catalog = type >= CATALOG_LIST && type < CATALOG_LIST + CATALOG_COUNT;
    int feed_request = type == FEED || is_catalog || type == IV_FEED || type == IV_FALLBACK || type == SUBSCRIPTIONS;
    if ((feed_request && id != serial) || (type == PLAY && id != play_id) ||
        ((type == COMMENTS || type == IV_COMMENTS) && id != comments_id))
        return;
    Json *response = cJSON_Parse(body);
    Json *data = get(response, "data");
    if (!cJSON_IsArray(data))
        data = NULL;
    int total = num(response, "total");
    if (type == CONFIG) {
        offline = !connected() || !response;
        if (!response) {
            char *stored = load_local("opentube.origins");
            if (stored)
                response = cJSON_Parse(stored);
            free(stored);
        }
        start_app(response);
    } else if (type == CARD) {
        if (id == card_id && cJSON_IsString(response) && *response->valuestring) {
            escape(response->valuestring);
            flush("share-summary");
        }
    } else if (type == PLAY)
        playback(response);
    else if (type == COMMENTS || type == IV_COMMENTS)
        display_comments(type == IV_COMMENTS ? get(response, "comments") : data, type == IV_COMMENTS);
    else if (type == SUGGEST && data) {
        channel_total = total;
        if (!offline && !(failed & PEER))
            html("online", "<span>Online</span>");
        cJSON_Delete(channels);
        channels = cJSON_DetachItemViaPointer(response, data);
        sidebar();
    } else if (type == COUNT && data) {
        video_total = total;
        sidebar();
    } else if (is_catalog) {
        int k = type - CATALOG_LIST;
        Catalog *catalog = &catalogs[k];
        pending &= ~(CATALOG << k);
        int matches = catalog->playlist ? same(str(response, "playlistId"), catalog->playlist)
                                        : same(str(response, "authorId"), catalog->uuid + 3);
        if (matches && cJSON_IsArray(get(response, "videos")))
            catalog->batch = cJSON_DetachItemFromObjectCaseSensitive(response, "videos");
        else
            failed |= CATALOG << k;
        finish_batch();
    } else if (feed_request && page == POST)
        receive_post(response, status, type == FEED ? PEER : IV);
    else if (type == SUBSCRIPTIONS) {
        shared_updated = num(response, "updated");
        if (cJSON_IsArray(response)) {
            shared_rows = response;
            response = NULL;
        } else if (cJSON_IsArray(get(response, "videos")))
            shared_rows = cJSON_DetachItemFromObjectCaseSensitive(response, "videos");
        shared_cursor = shared_rows ? shared_rows->child : NULL;
        receive_shared();
    } else if (type == IV_FEED || type == IV_FALLBACK)
        receive_iv(response, id, type, status);
    else if (type == FEED) {
        pending &= ~PEER;
        if (!data)
            failed |= PEER;
        else {
            if (page == LATEST)
                video_total = total;
            if (page == CHANNELS)
                channel_total = total;
            peer_batch = cJSON_DetachItemViaPointer(response, data);
            peer_offset += cJSON_GetArraySize(peer_batch);
            if (peer_batch->child && peer_offset < total)
                next_sources |= PEER;
            sidebar();
        }
        html("online", !data ? "<span class=off>Unavailable</span>" : "<span>Online</span>");
        finish_batch();
    }
    cJSON_Delete(response);
}

static Json *find_channel(int id, const char *value) {
    Json *entry;
    Catalog *catalog = catalog_for(value);
    if (catalog)
        return catalog->channel;
    if (page == SUB_CHANNELS) {
        Json *sources[] = {list(FOLLOWING), items};
        for (int i = 0; i < 2; i++)
            cJSON_ArrayForEach(entry, sources[i])
                if (iv_key(value) ? same(str(entry, "uuid"), value) :
                    (!is_iv(entry) && num(entry, "id") == id))
                    return entry;
    }
    if (iv_key(value)) {
        cJSON_ArrayForEach(entry, items) {
            Json *ch = get(entry, "channel");
            if (same(str(ch, "uuid"), value))
                return ch;
        }
        return NULL;
    }
    cJSON_ArrayForEach(entry, channels) if (num(entry, "id") == id) return entry;
    cJSON_ArrayForEach(entry, items) {
        Json *channel = page == CHANNELS ? entry : get(entry, "channel");
        if (num(channel, "id") == id)
            return channel;
    }
    return NULL;
}

static void configure_iv(void) {
    const char *value = get(library, "invidious") ? str(library, "invidious") : iv_default;
    iv_host = parse_instance(iv_origin, value);
    if (iv_host)
        fmt("<button class=source-info data-action=source><span>Invidious</span>%s " ICON("gear") "</button>", iv_host);
    flush("additional-source");
    sidebar();
}

static void source_dialog(void) {
    add("<p>Add Invidious videos to Home, search and Explore. This browser will send feed requests and searches to the instance you choose.</p>"
        "<label for=iv-url>Invidious instance URL</label>"
        "<form id=iv-form data-action-submit=save-source><input type=url id=iv-url maxlength=319 placeholder='https://video.example.org' value='");
    if (iv_host)
        escape(iv_origin);
    add("'><button class=pill>Save</button></form><small id=iv-error role=alert></small>");
    if (iv_host)
        add("<button class=action data-action=disable-source>" ICON("close") "Use PeerTube only</button>");
    if (get(library, "invidious"))
        add("<button class=action data-action=default-source>" ICON("refresh") "Restore server default</button>");
    show("Invidious feed");
}

#include "import_ui.h"

static void settings(void) {
    add("<p>Your follows, likes, bookmarks and watch history stay in this browser.</p>");
    if (import_enabled)
        add(import_owner ? "<button class=action data-action=logout>" ICON("user") "Sign out of OpenTube</button>"
                         : "<button class=action data-action=login>" ICON("user") "Sign in to OpenTube</button>");
    if (!installed())
        add("<button class=action data-action=install>" ICON("install") "Install OpenTube</button>");
    add("<button class=action data-action=source>" ICON("play") "Invidious feed</button>"
        "<button class=action data-action=pause>" ICON("history"));
    add(cJSON_IsTrue(get(library, "paused")) ? "Resume watch history" : "Pause watch history");
    add("</button><button class=action data-action=clear>" ICON(
        "close") "Clear watch history</button>"
                 "<button class=action data-action=shortcuts>" ICON(
                     "compass") "Keyboard shortcuts</button>"
                                "<button class=action data-action=about>" ICON(
                                    "external") "About OpenTube</button>");
    show("Settings");
}

static void share_dialog(Json *video, int index) {
    add("<div class=share-preview>");
    thumbnail(video);
    add("<div><strong>");
    escape(str(video, "name"));
    add("</strong><small id=share-summary>");
    escape(str(get(video, "channel"), "displayName"));
    add("</small></div></div>");
    if (has_share_sheet())
        fmt("<button class=action data-action=native-share data-value=%d>"
            ICON("share") "Share via apps…</button>", index);
    fmt("<button class=action data-action=email data-value=%d>"
        ICON("mail") "Share by email</button>", index);
    add("<hr>");
    const char *provider = is_iv(video) ? "Invidious" : "PeerTube";
    if (local_host())
        fmt("<p>Use the public %s link to share with others. Your OpenTube link works only on this device.</p>", provider);
    fmt("<button class=action data-action=copy-post data-value=%d>"
        ICON("copy") "Copy post link</button>", index);
    fmt("<button class=action data-action=copy data-value=%d>"
        ICON("copy") "Copy public %s link</button>", index, provider);
    remote_link(video, is_iv(video) ? "Watch on Invidious" : "Watch on PeerTube");
    show("Share post");
    const char *key = str(video, "uuid");
    card_id++;
    if (!offline && (valid_uuid(key) || (iv_key(key) && strlen(key) == 14))) {
        char path[48];
        snprintf(path, sizeof path, "/card/%.36s", key);
        request(path, CARD, card_id);
    }
}

static void video_action(const char *action, int index) {
    Json *v = cJSON_GetArrayItem(items, index);
    if (!v || page == CHANNELS || page == SUB_CHANNELS)
        return;
    if ((same(action, "import") || same(action, "publish")) && import_owner && is_iv(v)) {
        if (offline) {
            toast("Connect to import videos.");
            return;
        }
        if (same(action, "publish")) {
            modal(NULL);
            html("import-status", "Starting import…");
            import_command(str(v, "uuid") + 3);
            return;
        }
        add("<strong>");
        escape(str(v, "name"));
        add("</strong><p>Save an MP4 on the server and publish a public copy on the PeerTube upload channel. "
            "Only publish videos you have permission to share.</p>");
        fmt("<button class=pill data-action=publish data-value=%d>Download and publish</button>", index);
        show("Publish on PeerTube?");
    } else if (same(action, "play"))
        video_request(v, index, PLAY);
    else if (same(action, "embed") && index == playing)
        playback(NULL);
    else if (same(action, "comments"))
        video_request(v, index, COMMENTS);
    else if (same(action, "share"))
        share_dialog(v, index);
    else if (same(action, "copy") || same(action, "copy-post") ||
             same(action, "native-share") || same(action, "email")) {
        char url[LINK_SIZE];
        int via_app = same(action, "native-share") || same(action, "email");
        if (same(action, "copy") || (via_app && local_host()))
            watch_url(v, url);
        else
            snprintf(url, sizeof url, "/post/%.36s", str(v, "uuid"));
        modal(NULL);
        share_link(url, str(v, "name"), action);
    } else if (same(action, "more")) {
        add("<div class=person>");
        Json *ch = get(v, "channel");
        channel_link(ch, 1);
        add("<div class=identity>");
        channel_link(ch, 0);
        add("</div>");
        follow_button(ch);
        add("</div><hr>");
        fmt("<button class=action data-action=share data-value=%d>" ICON("share") "Share post</button>", index);
        fmt("<button class=action data-action=copy data-value=%d>" ICON("copy") "Copy video link</button>", index);
        remote_link(v, is_iv(v) ? "Watch on Invidious" : "Watch on PeerTube");
        show("Video options");
    } else if (same(action, "like") || same(action, "save")) {
        enum Page key = same(action, "like") ? LIKES : BOOKMARKS;
        toggle(key, v);
        if (page == key)
            open_page();
        else {
            char target[32];
            snprintf(target, sizeof target, "actions%d", index);
            actions(v, index);
            flush(target);
        }
    }
}

EMSCRIPTEN_KEEPALIVE void copied(void) { toast("Link copied"); }

EMSCRIPTEN_KEEPALIVE
void dispatch(const char *action, const char *value) {
    int index = isdigit((unsigned char)*value) && strlen(value) <= 10 ? atoi(value) : 0;
    if (same(action, "route"))
        route(value);
    else if (same(action, "theatre"))
        toggle_theatre();
    else if (same(action, "close"))
        modal(NULL);
    else if (same(action, "login") && import_enabled)
        login_dialog();
    else if (same(action, "logout") && import_owner) {
        import_command("logout");
        modal(NULL);
    } else if (same(action, "dismiss-import"))
        html("import-status", "");
    else if (same(action, "install")) {
        modal(NULL);
        if (!offer_install()) {
            add("<p>On iPhone or iPad, open this site in Safari, tap Share and choose Add to Home Screen.</p>"
                "<p>On Android or desktop, open the browser menu and look for Install OpenTube, "
                "Install app or Add to Home Screen.</p>"
                "<p>Open the app online once to save recent posts for offline browsing.</p>");
            show("Install OpenTube");
        }
    } else if (same(action, "offline")) {
        offline = 1;
        offline_notice(1);
        html("online", "<span class=off>Offline</span>");
        if (pending)
            open_page();
        else if (next_sources || page <= FOLLOWING)
            html("tail", "");
    } else if (same(action, "online") || same(action, "refresh")) {
        offline = !connected();
        offline_notice(offline);
        if (offline) {
            toast("You’re offline. Connect to refresh.");
            return;
        }
        api_request("video-channels?count=3", SUGGEST, 0);
        int keep_page = playing >= 0 || in_library() || (page == CHANNEL && items && items->child);
        if (same(action, "refresh") || !keep_page)
            open_page();
    } else if (same(action, "retry"))
        open_page();
    else if (same(action, "morepage"))
        load_page();
    else if (same(action, "settings"))
        settings();
    else if (same(action, "source"))
        source_dialog();
    else if (same(action, "save-source") || same(action, "disable-source") || same(action, "default-source")) {
        char origin[ORIGIN_SIZE] = {0};
        if (same(action, "save-source") && *value && !parse_instance(origin, value)) {
            html("iv-error", "Enter an HTTP or HTTPS instance URL without credentials or a video path.");
            return;
        }
        cJSON_DeleteItemFromObject(library, "invidious");
        if (!same(action, "default-source"))
            cJSON_AddStringToObject(library, "invidious", origin);
        persist();
        configure_iv();
        modal(NULL);
        if (iv_host && (page == POST || page == CHANNEL) && (iv_key(term) || catalog_for(term)))
            open_page();
        else
            go("latest");
    } else if (same(action, "pause")) {
        int paused = cJSON_IsTrue(get(library, "paused"));
        cJSON_DeleteItemFromObject(library, "paused");
        cJSON_AddBoolToObject(library, "paused", !paused);
        persist();
        settings();
    } else if (same(action, "clear")) {
        add("<p>This removes all watched videos from your local profile.</p>"
            "<button class=pill data-action=confirm>Clear history</button>");
        show("Clear watch history?");
    } else if (same(action, "confirm")) {
        cJSON_ReplaceItemInObject(library, "history", cJSON_CreateArray());
        persist();
        modal(NULL);
        if (page == HISTORY)
            open_page();
        toast("History cleared");
    } else if (same(action, "search")) {
        add("<form role=search>" ICON(
            "search") "<input type=search maxlength=120 required placeholder='Search OpenTube' aria-label='Search videos'></form>");
        show("Search");
    } else if (same(action, "submit") && *value && strlen(value) < sizeof term) {
        char path[1550] = "search/";
        encode(path + 7, value);
        modal(NULL);
        go(path);
    } else if (same(action, "about")) {
        fmt("<p>OpenTube reads the public PeerTube catalog at %s.</p>"
            "<a class=blue href='%s'" EXTERNAL ">Visit PeerTube " ICON("external") "</a>", instance_host, instance);
        if (iv_host)
            fmt("<p>Additional videos and search results come from %s.</p>"
                "<a class=blue href='%s'" EXTERNAL ">Visit Invidious " ICON("external") "</a>", iv_host, iv_origin);
        show("About OpenTube");
    } else if (same(action, "shortcuts")) {
        add("<p>/ &nbsp; Search</p><p>H &nbsp; Home</p><p>E &nbsp; Explore</p>"
            "<p>B &nbsp; Bookmarks</p><p>T &nbsp; Toggle theatre mode</p>"
            "<p>Esc &nbsp; Exit theatre mode or close dialog</p>");
        show("Keyboard shortcuts");
    } else if (same(action, "follow")) {
        Json *channel = find_channel(index, value);
        if (!channel)
            return;
        toggle(FOLLOWING, channel);
        modal(NULL);
        sidebar();
        if (page == FOLLOWING)
            open_page();
        else if (page == CHANNELS || page == CHANNEL || page == SUB_CHANNELS)
            render(0);
    } else
        video_action(action, index);
}

EMSCRIPTEN_KEEPALIVE
int shortcut(const char *key) {
    if (same(key, "t") || (same(key, "Escape") && in_theatre()))
        return toggle_theatre();
    if (in_theatre())
        return 0;
    if (same(key, "/"))
        dispatch("search", "");
    else if (same(key, "h"))
        go("latest");
    else if (same(key, "e"))
        go("explore");
    else if (same(key, "b"))
        go("bookmarks");
    else
        return 0;
    return 1;
}

/* Profiles saved before instance selection used a single storage key.
 * Only import one if its saved URLs belong to this instance. */
static Json *read_profile(void) {
    char *stored = load_local(storage_key);
    if (stored) {
        Json *profile = cJSON_Parse(stored);
        free(stored);
        return profile;
    }
    char *legacy = load_local("opentube.v1");
    if (!legacy)
        return NULL;
    Json *profile = cJSON_Parse(legacy);
    free(legacy);
    size_t len = strlen(instance);
    Json *collection, *entry;
    cJSON_ArrayForEach(collection, profile) {
        cJSON_ArrayForEach(entry, collection) {
            const char *url = str(entry, "url");
            if (!strncmp(url, instance, len) && url[len] == '/')
                return profile;
        }
    }
    cJSON_Delete(profile);
    return NULL;
}

static void start_app(Json *config) {
    instance_host = parse_instance(instance, str(config, "peertube"));
    parse_instance(iv_default, str(config, "invidious"));
    if (!instance_host) {
        if (offline) {
            html("feed", "<div class=status><h2>Connect to open OpenTube</h2>"
                         "Open the app online once to save posts for offline browsing.<br>"
                         "<button class=pill onclick='location.reload()'>Reload</button></div>");
            return;
        }
        html("feed", "<div class=status>Unable to load the PeerTube configuration. "
                     "Check PEERTUBE_URL and restart OpenTube.</div>");
        return;
    }
    if (!offline) {
        char origins[2 * ORIGIN_SIZE + 64];
        snprintf(origins, sizeof origins, "{\"peertube\":\"%s\",\"invidious\":\"%s\"}", instance, iv_default);
        save_local("opentube.origins", origins);
    }
    offline_notice(offline);
    fmt("<a href='%s'" EXTERNAL ">%s " ICON("external") "</a>", instance, instance_host);
    flush("instance-link");
    snprintf(storage_key, sizeof storage_key, "opentube.v1:%s", instance);
    library = read_profile();
    if (!cJSON_IsObject(library)) {
        cJSON_Delete(library);
        library = cJSON_CreateObject();
    }
    enum Page keys[] = {BOOKMARKS, LIKES, HISTORY, FOLLOWING};
    for (int i = 0; i < 4; i++) {
        if (cJSON_IsArray(list(keys[i])))
            continue;
        cJSON_DeleteItemFromObject(library, paths[keys[i]]);
        cJSON_AddArrayToObject(library, paths[keys[i]]);
    }
    for (int i = 0; i < CATALOG_COUNT; i++) {
        Catalog *catalog = &catalogs[i];
        catalog->channel = cJSON_CreateObject();
        cJSON_AddStringToObject(catalog->channel, "uuid", catalog->uuid);
        cJSON_AddStringToObject(catalog->channel, "name", catalog->slug);
        cJSON_AddStringToObject(catalog->channel, "displayName", catalog->name);
    }
    import_enabled = cJSON_IsTrue(get(config, "imports")) && !strncmp(instance, "https://", 8);
    if (import_enabled)
        init_imports();
    configure_iv();
    bind_browser();
    if (offline) {
        html("online", "<span class=off>Offline</span>");
        return;
    }
    api_request("video-channels?count=3", SUGGEST, 0);
    if (page != LATEST)
        api_request("videos?count=1&nsfw=false", COUNT, 0);
}

int main(void) {
    init_strings();
    if (connected())
        request("/config", CONFIG, 0);
    else
        received(CONFIG, 0, "", 0);
    return 0;
}
