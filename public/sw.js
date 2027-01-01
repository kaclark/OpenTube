// The HTML registers a new worker URL whenever the shell changes.
const build = new URL(self.location.href).searchParams.get("v");
const shell = "opentube-shell-" + build;
const pictures = "opentube-thumbnails-v1";
const files = [
  "/", "/manifest.json", "/logo.svg", "/night.svg", "/inter.woff2", "/maven.webp",
  "/apple-touch-icon.png", "/icon-192.png", "/icon-512.png", "/maskable-512.png",
  ...["js", "wasm", "css"].map(ext => "/ot-" + build + "." + ext)
];
const catalogs = [
  "/centre-place-lectures.json", "/esoterica.json",
  "/religion-for-breakfast.json", "/lets-talk-religion.json"
];

self.addEventListener("install", event => event.waitUntil((async () => {
  if (!/^[a-f0-9]{16}$/.test(build)) throw Error("Missing shell version");
  const cache = await caches.open(shell);
  // Fetch a complete, matching release before replacing the working offline copy.
  const page = await fetch("/", {cache: "reload"});
  if (!page.ok || !(await page.clone().text()).includes("/sw.js?v=" + build))
    throw Error("Mismatched app shell");
  await cache.addAll(files.slice(1).map(path => new Request(path, {cache: "reload"})));
  const wasm = await cache.match("/ot-" + build + ".wasm");
  const loader = await cache.match("/ot-" + build + ".js");
  if (!WebAssembly.validate(await wasm.arrayBuffer()) ||
      !(await loader.text()).includes("ot-" + build + ".wasm")) {
    await caches.delete(shell);
    throw Error("Invalid or mismatched WebAssembly bundle");
  }
  await cache.put("/", page);
  await Promise.allSettled(catalogs.map(path => cache.add(new Request(path, {cache: "reload"}))));
  await self.skipWaiting();
})()));

self.addEventListener("activate", event => event.waitUntil((async () => {
  for (const key of await caches.keys())
    if (key.startsWith("opentube-shell-") && key !== shell) await caches.delete(key);
  await self.clients.claim();
})()));

async function fresh(request, path) {
  const controller = new AbortController();
  const timeout = setTimeout(() => controller.abort(), 5000);
  try {
    const response = await fetch(request, {signal: controller.signal});
    if (response.ok) {
      if (path !== "/" && response.headers.get("content-type")?.includes("application/json"))
        await (await caches.open(shell)).put(path, response.clone()).catch(() => {});
      return response;
    }
    if (response.status < 500) return response;
  } catch (_) {
    // The origin is unreachable. Fall back to the installed version.
  } finally {
    clearTimeout(timeout);
  }
  return (await caches.match(path, {cacheName: shell})) || Response.error();
}

// Keep only public images that can be read without cookies. Video streams,
// search, comments, account requests and subscription responses bypass this worker.
async function thumbnail(event) {
  const request = event.request;
  const cache = await caches.open(pictures);
  const hit = await cache.match(request.url);
  if (hit) return hit;
  try {
    const response = await fetch(request.url, {credentials: "omit", mode: "cors"});
    if (response.ok && response.headers.get("content-type")?.startsWith("image/") &&
        !/private|no-store/i.test(response.headers.get("cache-control") || "")) {
      event.waitUntil((async () => {
        await cache.put(request.url, response.clone());
        const keys = await cache.keys();
        await Promise.all(keys.slice(0, -48).map(key => cache.delete(key)));
      })().catch(() => {}));
    }
    return response;
  } catch (_) {
    try { return await fetch(request); }
    catch (_) { return (await caches.match("/night.svg", {cacheName: shell})) || Response.error(); }
  }
}

self.addEventListener("fetch", event => {
  const r = event.request;
  if (r.method !== "GET" || r.headers.has("range") || r.headers.has("authorization")) return;
  const url = new URL(r.url);
  const path = url.pathname;
  if (url.origin === self.location.origin) {
    if (r.mode === "navigate" && (path === "/" || path === "/index.html" || path.startsWith("/post/")))
      event.respondWith(fresh(r, "/"));
    else if (!url.search && catalogs.includes(path))
      event.respondWith(fresh(r, path));
    else if (!url.search && path !== "/" && files.includes(path))
      event.respondWith(caches.match(path, {cacheName: shell}).then(hit => hit || fetch(r)));
  } else if (!url.search && (r.destination === "image" || (!r.destination && r.credentials === "omit")) &&
             /^\/(vi\/[\w-]{11}\/maxres\.jpg|static\/(previews|thumbnails)\/[\w.-]+)$/.test(path)) {
    event.respondWith(thumbnail(event));
  }
});
