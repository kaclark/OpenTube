#pragma once

/* Only the browser handles the HttpOnly cookie. Credentials stay on OpenTube. */
EM_JS(void, init_imports, (), {
    let epoch = 0, timer;
    const post = (path, body) => fetch(path, {
        method:'POST', credentials:'same-origin', cache:'no-store', redirect:'error',
        headers:{'Content-Type':path === '/auth/login' ? 'application/json' : 'text/plain'},
        body, signal:AbortSignal.timeout(10000)
    });
    const respond = (status, body, mode) =>
        Module.ccall('import_result', null, ['number', 'string', 'number'], [status,body,mode]);
    const command = async (operation, credentials) => {
        clearTimeout(timer);
        const current = ++epoch;
        const mode = credentials ? 1 : operation === 'session' ? 2 : operation === 'logout' ? 3 : 0;
        try {
            if (credentials) {
                const login = await post('/auth/login', JSON.stringify(credentials));
                if (current !== epoch) return;
                if (!login.ok) return respond(login.status, "", mode);
            }
            const response = await post(operation === 'logout' ? '/auth/logout' : '/imports', operation);
            const data = await response.text();
            if (current === epoch) respond(response.status, data, mode);
        } catch (_) {
            if (current === epoch) respond(503, "", mode);
        }
    };
    Module.importCommand = command;
    Module.pollImport = () => {
        clearTimeout(timer);
        timer = setTimeout(() => command('status'), 5000);
    };
    Module.signIn = async form => {
        const button = form.querySelector('button');
        if (button.disabled) return;
        button.disabled = true;
        const credentials = {username:form.elements.username.value.trim(), password:form.elements.password.value};
        form.elements.password.value = "";
        try {
            await command('session', credentials);
        } finally {
            button.disabled = false;
        }
    };
    command('session');
})
EM_JS(void, import_command, (const char *value), { Module.importCommand(UTF8ToString(value)); })
EM_JS(void, poll_import, (), { Module.pollImport(); })

static void login_dialog(void) {
    add("<p>Sign in with your local OpenTube admin account to download and publish videos.</p>"
        "<form id=owner-login method=post><label>Username<input name=username autocomplete=username maxlength=64 required></label>"
        "<label>Password<input name=password type=password autocomplete=current-password maxlength=256 required></label>"
        "<small id=login-error role=alert></small><button class=pill>Sign in</button></form>");
    show("Sign in to OpenTube");
}

static void change_owner(const char *username) {
    int active = username && *username;
    if (active == import_owner)
        return;
    import_owner = active;
    if (active) {
        escape(username);
        add("<small>Admin</small>");
        flush("profile-label");
    } else {
        html("profile-label", "Guest<small>Local profile</small>");
        html("import-status", "");
    }
    render(0);
}

enum { IMPORT_UPDATE, IMPORT_LOGIN, IMPORT_RESTORE, IMPORT_LOGOUT };

EMSCRIPTEN_KEEPALIVE
void import_result(int status, const char *text, int mode) {
    if (mode == IMPORT_LOGOUT) {
        if (status == 200) {
            change_owner(NULL);
            toast("Signed out of OpenTube");
        } else {
            toast("Could not confirm sign-out. Try again.");
        }
        return;
    }
    if (status == 401 || status == 403 || (mode != IMPORT_UPDATE && status != 200)) {
        change_owner(NULL);
        if (mode == IMPORT_LOGIN)
            html("login-error", status == 401 ? "Check your username and password." :
                status == 429 ? "Too many attempts. Try again in a minute." : "Sign-in is unavailable. Try again later.");
        else if (mode == IMPORT_UPDATE)
            toast("Your session ended. Sign in again to import.");
        return;
    }
    Json *result = cJSON_Parse(text);
    if (mode == IMPORT_LOGIN || mode == IMPORT_RESTORE) {
        change_owner(str(result, "username"));
        if (mode == IMPORT_LOGIN) {
            if (import_owner) {
                modal(NULL);
                toast("Signed in to OpenTube");
            } else {
                html("login-error", "Sign-in requires HTTPS and cookies.");
            }
        }
    }
    if (!import_owner) {
        cJSON_Delete(result);
        return;
    }
    const char *state = str(result, "state");
    int busy = same(state, "checking") || same(state, "downloading") || same(state, "verifying") ||
               same(state, "converting") || same(state, "publishing");
    if (status == 409)
        toast("Another video is being imported.");
    if (same(state, "idle")) {
        html("import-status", "");
    } else {
        if (busy) {
            add(same(state, "publishing") ? "Uploading MP4 to PeerTube…" :
                same(state, "verifying") ? "Checking MP4…" :
                same(state, "converting") ? "Converting video to H.264 and AAC…" : "Downloading video…");
            poll_import();
        } else if (same(state, "published") && !strncmp(str(result, "link"), "/w/", 3)) {
            add("Uploaded to PeerTube. <a class=blue" EXTERNAL " href='");
            add(instance);
            escape(str(result, "link"));
            add("'>Open video " ICON("external") "</a>");
        } else if (same(state, "exists"))
            add("An MP4 for this video already exists. No duplicate was created.");
        else if (same(state, "check_upload"))
            add("MP4 saved. Check PeerTube before trying another upload.");
        else if (same(state, "space"))
            add("The media drive needs more free space.");
        else if (same(state, "download_failed"))
            add("Download or MP4 verification failed. Nothing was uploaded.");
        else
            add("The importer is unavailable. Check the worker and media drive.");
        if (!busy)
            add("<button data-action=dismiss-import aria-label='Dismiss import status'>" ICON("close") "</button>");
        flush("import-status");
    }
    cJSON_Delete(result);
}
