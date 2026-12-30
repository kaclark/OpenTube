#pragma once

/* The browser sends credentials directly to the configured PeerTube instance.
 * Its short-lived access token stays in this tab, outside storage and Wasm. */
EM_JS(void, init_imports, (const char *origin), {
    const api = UTF8ToString(origin) + '/api/v1/';
    let access = "", epoch = 0, timer;
    const respond = (status, body, login) =>
        Module.ccall('import_result', null, ['number', 'string', 'number'], [status,body,+login]);
    const clearAccess = () => {
        const token = access;
        access = "";
        if (token) fetch(api + 'users/revoke-token', {
            method:'POST', credentials:'omit', cache:'no-store', redirect:'error', keepalive:true,
            headers:{Authorization:'Bearer ' + token}
        }).catch(() => {});
    };
    window.addEventListener('pagehide', event => {
        if (!event.persisted) clearAccess();
    });
    const command = async (operation, login = false) => {
        clearTimeout(timer);
        if (operation === 'logout') {
            epoch++;
            clearAccess();
            return;
        }
        const current = ++epoch;
        try {
            const response = await fetch('/imports', {
                method:'POST', credentials:'omit', cache:'no-store', redirect:'error',
                headers:{Authorization:'Bearer ' + access}, body:operation,
                signal:AbortSignal.timeout(10000)
            });
            const data = await response.text();
            if (current !== epoch) return;
            respond(response.status, data, login);
        } catch (_) {
            if (current === epoch) respond(503, "", login);
        }
    };
    Module.importCommand = command;
    Module.pollImport = () => {
        clearTimeout(timer);
        timer = setTimeout(() => command('status'), 5000);
    };
    Module.signIn = async form => {
        const current = ++epoch;
        const button = form.querySelector('button');
        button.disabled = true;
        try {
            const clientResponse = await fetch(api + 'oauth-clients/local', {
                credentials:'omit', cache:'no-store', redirect:'error', signal:AbortSignal.timeout(10000)
            });
            if (!clientResponse.ok || !form.isConnected) throw Error();
            const client = await clientResponse.json();
            const body = new URLSearchParams({
                grant_type:'password', response_type:'code',
                client_id:client.client_id, client_secret:client.client_secret,
                username:form.elements.username.value.trim(), password:form.elements.password.value
            });
            form.elements.password.value = "";
            const response = await fetch(api + 'users/token', {
                credentials:'omit', cache:'no-store', redirect:'error', method:'POST', body, signal:AbortSignal.timeout(15000)
            });
            const token = await response.json();
            if (current !== epoch || !form.isConnected) return;
            if (!response.ok || !token.access_token) return respond(401, "", true);
            access = token.access_token;
            await command('session', true);
        } catch (_) {
            if (current === epoch) respond(503, "", true);
        } finally {
            button.disabled = false;
        }
    };
})
EM_JS(void, import_command, (const char *value), { Module.importCommand(UTF8ToString(value)); })
EM_JS(void, poll_import, (), { Module.pollImport(); })

static void login_dialog(void) {
    add("<p>Sign in with the PeerTube account that owns the upload channel. Your password goes directly to ");
    escape(instance_host);
    add(". Signing out or reloading this tab ends access.</p>"
        "<form id=owner-login method=post><label>PeerTube username<input name=username autocomplete=username required></label>"
        "<label>Password<input name=password type=password autocomplete=current-password required></label>"
        "<small id=login-error role=alert></small><button class=pill>Sign in</button></form>");
    show("Sign in to PeerTube");
}

static void change_owner(int active) {
    if (active == import_owner)
        return;
    import_owner = active;
    html("profile-label", active ? "Owner<small>PeerTube</small>" : "Guest<small>Local profile</small>");
    if (!active)
        html("import-status", "");
    render(0);
}

EMSCRIPTEN_KEEPALIVE
void import_result(int status, const char *text, int login) {
    if (status == 401 || status == 403 || (login && status != 200)) {
        import_command("logout");
        change_owner(0);
        if (login)
            html("login-error", status == 401 ? "Sign-in failed. Check your username and password." :
                status == 403 ? "Only the upload channel owner can import videos." : "Sign-in is unavailable. Try again later.");
        else
            toast("Your session ended. Sign in again to import.");
        return;
    }
    if (login) {
        change_owner(1);
        modal(NULL);
        toast("Signed in to PeerTube");
    }
    if (!import_owner)
        return;
    Json *result = cJSON_Parse(text);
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
