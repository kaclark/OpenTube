#pragma once
#include <emscripten.h>

/* Browser primitives only. Data, routing, rendering and actions live in Wasm. */
EM_JS(void, init_strings, (), {
    Module.toWasm = text => {
        const size = lengthBytesUTF8(text) + 1;
        const p = Module._malloc(size);
        stringToUTF8(text,p,size);
        return p;
    };
})
EM_JS(void, bind_browser, (), {
    const send = (action, value = "") =>
        Module.ccall('dispatch', null, ['string','string'], [action, value]);
    const dialog = document.querySelector('dialog');
    document.addEventListener('click', e => {
        const post = e.target.closest('a.permalink');
        if (post && !e.button && !e.metaKey && !e.ctrlKey && !e.shiftKey && !e.altKey) {
            e.preventDefault();
            history.pushState(null, "", post.href);
            route();
            return;
        }
        const button = e.target.closest('[data-action]');
        if (button) send(button.dataset.action, button.dataset.value);
        if (e.target === dialog) {
            const r = dialog.getBoundingClientRect();
            if (e.clientX < r.left || e.clientX > r.right || e.clientY < r.top || e.clientY > r.bottom) dialog.close();
        }
        if (e.target.closest('dialog a')) dialog.close();
    });
    document.addEventListener('submit', e => {
        e.preventDefault();
        if (e.target.id === 'owner-login') return Module.signIn(e.target);
        send(e.target.dataset.actionSubmit || 'submit', e.target.querySelector('input').value.trim());
    });
    document.addEventListener('keydown', e => {
        if (e.target.tagName === 'INPUT' || e.ctrlKey || e.metaKey || e.altKey || dialog.open ||
            document.fullscreenElement || (e.repeat && e.key === 't')) return;
        if (Module.ccall('shortcut', 'number', ['string'], [e.key])) e.preventDefault();
    });
    const route = () => {
        const post = location.pathname.startsWith('/post/');
        let path = location.hash.slice(1);
        if (!path && post) path = location.pathname.slice(1);
        // Upgrade old hash links and clear a previous post path on feed navigation.
        if (location.hash && path.startsWith('post/') && /^[A-Za-z0-9:_-]+$/.test(path.slice(5)))
            history.replaceState(null, "", '/' + path);
        else if (post && location.hash)
            history.replaceState(null, "", '/' + location.hash);
        try { send('route', decodeURIComponent(path)); }
        catch (e) { if (e instanceof URIError) location.hash = 'latest'; else throw e; }
    };
    window.addEventListener('popstate', route);
    // Browsers can miss an online event if the page was reopened offline.
    const banner = document.getElementById('offline');
    let checking = false;
    const reconnect = async () => {
        if (banner.hidden || checking || !navigator.onLine || document.hidden) return;
        checking = true;
        const controller = new AbortController();
        const timer = setTimeout(() => controller.abort(), 5000);
        try {
            const r = await fetch('/config', {credentials:'omit', cache:'no-store', signal:controller.signal});
            if (r.ok && (await r.json()).peertube && navigator.onLine && !banner.hidden) send('online');
        } catch (_) {
            // Keep the saved feed until the instance is reachable.
        } finally {
            clearTimeout(timer);
            checking = false;
        }
    };
    window.addEventListener('online', reconnect);
    document.addEventListener('visibilitychange', reconnect);
    setInterval(reconnect, 8000);
    window.addEventListener('offline', () => send('offline'));
    // On the first visit the visible posters may have loaded before activation.
    if (navigator.serviceWorker && !navigator.serviceWorker.controller) {
        navigator.serviceWorker.addEventListener('controllerchange', () => {
            for (const img of Array.from(document.querySelectorAll('.media img')).slice(0, 8)) {
                if (img.currentSrc && new URL(img.currentSrc).origin !== location.origin)
                    fetch(img.currentSrc, {credentials:'omit'}).catch(() => {});
            }
        }, {once:true});
    }
    document.addEventListener('error', e => {
        if (e.target.tagName === 'IMG' && e.target.closest('.media') && !e.target.src.endsWith('/night.svg'))
            e.target.src = '/night.svg';
        if (e.target.tagName === 'VIDEO') send('embed', e.target.dataset.value);
    }, true);
    route();
})

EM_JS(int, connected, (), { return navigator.onLine; })
EM_JS(int, in_theatre, (), { return !!document.querySelector('.player.theatre'); })
EM_JS(int, toggle_theatre, (), {
    const player = document.querySelector('.player');
    if (!player) return 0;
    const active = player.classList.toggle('theatre');
    const button = player.querySelector('.theatre-toggle');
    button.title = active ? 'Exit theatre mode (Esc)' : 'Theatre mode (T)';
    button.focus({preventScroll:true});
    if (!active) {
        // Resizing the window can reflow the feed while the player is fixed.
        const rect = player.getBoundingClientRect();
        if (rect.top < document.querySelector('header').offsetHeight || rect.bottom > innerHeight)
            player.scrollIntoView({block:'center'});
    }
    return 1;
})
EM_JS(void, offline_notice, (int active), {
    document.getElementById('offline').hidden = !active;
})
EM_JS(int, installed, (), {
    return window.matchMedia('(display-mode: standalone)').matches || !!navigator.standalone;
})
EM_JS(int, offer_install, (), {
    if (!window.installPrompt) return 0;
    const event = window.installPrompt;
    window.installPrompt = null;
    event.prompt().catch(() => {});
    return 1;
})
EM_JS(void, request, (const char *url, int type, int serial), {
    const controller = new AbortController();
    const timeout = setTimeout(() => controller.abort(), UTF8ToString(url) === '/config' ? 5000 : 15000);
    let status = 0;
    fetch(UTF8ToString(url), {signal:controller.signal,credentials:'omit'})
        .then(r => { status = r.status; return r.ok ? r.text() : ""; })
        .catch(() => "")
        .then(text => {
            clearTimeout(timeout);
            const p = Module.toWasm(text);
            Module._received(type, serial, p, status);
            Module._free(p);
        });
})

EM_JS(void, html, (const char *id, const char *s), {
    const el = document.getElementById(UTF8ToString(id));
    if (el) el.innerHTML = UTF8ToString(s);
})
EM_JS(void, append_html, (const char *id, const char *s), {
    document.getElementById(UTF8ToString(id)).insertAdjacentHTML('beforeend', UTF8ToString(s));
})
EM_JS(void, highlight, (const char *scope, const char *hash), {
    document.querySelectorAll(UTF8ToString(scope)).forEach(a => {
        if (a.hash === '#' + UTF8ToString(hash)) a.setAttribute('aria-current','page');
        else a.removeAttribute('aria-current');
    });
})
EM_JS(void, go, (const char *path), {
    const next = '#' + UTF8ToString(path);
    if (location.hash === next) window.dispatchEvent(new Event('popstate'));
    else location.hash = next;
})
EM_JS(void, top_page, (const char *title, const char *query), {
    window.scrollTo(0,0);
    document.title = UTF8ToString(title) + ' / OpenTube';
    document.getElementById('title').textContent = UTF8ToString(title);
    document.getElementById('query').value = UTF8ToString(query);
})
EM_JS(void, modal, (const char *title), {
    const d = document.querySelector('dialog');
    if (!title) { d.close(); return; }
    document.getElementById('dialog-title').textContent = UTF8ToString(title);
    d.showModal();
    d.scrollTop = 0;
    const input = d.querySelector('input'); if (input) input.focus();
})
EM_JS(void, toast, (const char *s), {
    const el = document.getElementById('toast');
    el.textContent = UTF8ToString(s);
    clearTimeout(Module.hide);
    Module.hide = setTimeout(() => el.textContent = "", 2500);
})
EM_JS(char *, load_local, (const char *key), {
    try {
        const value = localStorage.getItem(UTF8ToString(key));
        return value ? Module.toWasm(value) : 0;
    }
    catch (e) { return 0; }
})
EM_JS(int, save_local, (const char *key, const char *s), {
    try { localStorage.setItem(UTF8ToString(key),UTF8ToString(s)); return 1; }
    catch (e) { return 0; }
})
EM_JS(int, local_host, (), {
    const host = location.hostname;
    return host === 'localhost' || host.endsWith('.localhost') || host.startsWith('127.') ||
           host === '[::1]' || host === '0.0.0.0';
})
EM_JS(int, has_share_sheet, (), {
    return typeof navigator.share === 'function';
})
EM_JS(void, share_link, (const char *url, const char *title, const char *action), {
    const link = new URL(UTF8ToString(url), location.origin + location.pathname).href;
    const method = UTF8ToString(action);
    if (method === 'email') {
        const subject = encodeURIComponent(UTF8ToString(title)).replace(/%0[AD]/g, '%20');
        location.href = 'mailto:?subject=' + subject + '&body=' + encodeURIComponent(link);
        return;
    }
    const copy = () => {
        const manual = () => prompt('Copy link', link);
        if (!navigator.clipboard || !navigator.clipboard.writeText) return manual();
        navigator.clipboard.writeText(link).then(() => Module._copied(), manual);
    };
    if (method !== 'native-share') return copy();
    navigator.share({title: UTF8ToString(title), url: link}).catch(error => {
        if (error.name !== 'AbortError') copy();
    });
})
EM_JS(double, elapsed_ms, (const char *s), {
    return Date.now() - Date.parse(UTF8ToString(s));
})
