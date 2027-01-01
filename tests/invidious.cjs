// Deterministic browser checks for the optional second source, with no third-party requests.
const { chromium } = require("playwright");
const assert = require("node:assert/strict");

async function check(p) {
  const app = process.env.OPENTUBE_URL || "http://127.0.0.1:8881";
  const peer = "https://peer.example.org";
  const iv = "https://iv.example.org";
  const alt = "https://alternate.example.org";
  const video = {
    videoId: "abcdefghijk",
    title: "Sample <video>",
    author: "Example",
    authorId: "UCexample",
    lengthSeconds: 125,
    viewCount: 300,
    published: 1720000000,
  };
  const post = {
    uuid: "dabb0684-c455-42eb-9e40-b94283aa5777",
    name: "PeerTube post",
    duration: 120,
    publishedAt: "2025-01-10T12:00:00Z",
    channel: { id: 1, name: "peer", displayName: "Peer" },
  };
  let offline = "";
  const seen = [];
  const errors = [];
  p.on("pageerror", (error) => errors.push(error.message));
  p.setDefaultTimeout(5000);
  await p.route("**/*", (route) => {
    const url = new URL(route.request().url());
    const json = (body) =>
      route.fulfill({
        json: body,
        headers: { "access-control-allow-origin": "*" },
      });
    if (url.origin === new URL(app).origin && url.pathname.startsWith("/card/"))
      return json("Example · 2:05 — A sample <video> description.");
    if (url.origin === new URL(app).origin && url.pathname === "/subscriptions")
      return json([video, { ...video, videoId: "subscr12345", title: "Subscription video" }]);
    if (url.origin === new URL(app).origin)
      return url.pathname === "/config"
        ? json({ peertube: peer, invidious: iv })
        : route.continue();
    if (url.origin === offline) return route.abort();
    if (url.origin === peer)
      return json({
        total: 1,
        data: [url.pathname.includes("video-channels") ? post.channel : post],
      });
    seen.push(url.href);
    if (url.pathname.startsWith("/vi/"))
      return route.fulfill({ path: "public/night.svg" });
    if (url.pathname.startsWith("/embed/"))
      return route.fulfill({ body: "video player" });
    if (url.pathname.startsWith("/api/v1/videos/")) return json(video);
    if (url.pathname === "/api/v1/search") return json([video]);
    return json([
      video,
      video,
      {
        ...video,
        title: post.name,
        videoId: "mirror12345",
        lengthSeconds: 121,
      },
    ]);
  });
  const click = (s) => p.locator(s).first().click();
  const ivPost = p.locator("article:has(.source)").filter({ hasText: video.title });
  await p.goto(app);
  await ivPost.waitFor();
  assert.equal(await p.locator("article").count(), 3);
  await p.getByText("Subscription video", { exact: true }).waitFor();
  assert.equal(await ivPost.locator(".title").innerText(), video.title);
  await ivPost.locator(".save").click();
  await ivPost.locator("[data-action=share]").click();
  await p.locator("#share-summary:has-text('A sample')").waitFor();
  assert.equal(await p.locator("#share-summary").textContent(), "Example · 2:05 — A sample <video> description.");
  assert.equal(await p.locator("#share-summary video").count(), 0);
  assert.equal(
    await p.locator("dialog a").getAttribute("href"),
    iv + "/watch?v=" + video.videoId,
  );
  await p.keyboard.press("Escape");
  await ivPost.locator(".permalink").click();
  await p.waitForURL("**/post/iv:*");
  await ivPost.locator(".media button").click();
  assert(
    (await p.locator("iframe").getAttribute("src")).startsWith(
      iv + "/embed/" + video.videoId,
    ),
  );
  const frame = p.locator(".media iframe");
  const theatre = p.getByRole("button", {name: "Theatre mode", exact: true});
  const exit = p.getByRole("button", {name: "Exit theatre mode"});
  const checkWindow = async () => {
    assert.deepEqual(await frame.boundingBox(), {x: 0, y: 0, ...p.viewportSize()});
    assert.equal(await p.evaluate(() => document.fullscreenElement), null);
  };
  const inline = await frame.boundingBox();
  const original = await frame.elementHandle();
  await theatre.click();
  await checkWindow();
  await p.keyboard.press("Escape");
  assert.deepEqual(await frame.boundingBox(), inline);
  assert(await original.evaluate(el => el.isConnected));
  await click("nav [href='#bookmarks']");
  await p.locator(".save.selected").waitFor();
  await click(".source-info");
  await p.fill("#iv-url", alt + "/api/v1");
  await p.press("#iv-url", "Enter");
  await p.waitForURL("**/#latest");
  await p.locator(".caught").waitFor();
  assert(seen.includes(alt + "/api/v1/popular"));
  assert.equal(await p.getByText("Subscription video", { exact: true }).count(), 0);
  await p.fill("#query", "a&b");
  await p.press("#query", "Enter");
  await p.locator("#title:has-text('Results for')").waitFor();
  await p.waitForURL("**/#search/**");
  await ivPost.waitFor();
  assert(seen.some((u) => new URL(u).searchParams.get("q") === "a&b"));
  offline = alt;
  await p.reload();
  await p.locator(".retry").waitFor();
  assert.equal(await p.locator("article .title").innerText(), post.name);
  offline = peer;
  await click(".retry");
  await ivPost.waitFor();
  assert.equal(await p.locator("article").count(), 1);
  offline = "";
  await click(".source-info");
  await click("[data-action=disable-source]");
  await p.waitForURL("**/#latest");
  await p.reload();
  await p.locator(".caught").waitFor();
  assert.equal(await ivPost.count(), 0);
  await click("nav [data-action=settings]");
  await click("dialog [data-action=source]");
  await click("[data-action=default-source]");
  await ivPost.waitFor();
  assert(
    (await p.locator(".source-info").innerText()).includes(new URL(iv).host),
  );
  const catalog = require("../public/centre-place-lectures.json");
  const links = catalog.videos.map(v => "/post/iv:" + v.videoId);
  assert.equal(new Set(links).size, 282);
  await click("nav [href='#channels']");
  await click(".channel-row .name[href='#channel/centre-place-lectures']");
  const lectures = p.locator("article .permalink");
  await lectures.nth(281).waitFor({state: "attached"});
  assert.deepEqual(await lectures.evaluateAll(nodes => nodes.map(a => a.pathname)), links);
  await click(".channel-row [data-action=follow]");
  // Catalog posts use content-visibility, which can clip fixed descendants.
  await p.locator("article .media button").nth(4).click();
  await theatre.click();
  await checkWindow();
  const desktop = p.viewportSize();
  await p.setViewportSize({width: 375, height: 730});
  await checkWindow();
  await exit.click();
  const restored = await frame.boundingBox();
  assert(restored.y >= 0 && restored.y + restored.height <= 730);
  await p.setViewportSize(desktop);
  await click("article [data-action=share]");
  assert.equal(await p.locator("dialog a").getAttribute("href"),
    iv + "/watch?v=" + catalog.videos[0].videoId);
  await p.keyboard.press("Escape");
  await p.goto(app + "/#following");
  await p.locator("[href='#following'][aria-current]").waitFor();
  await lectures.nth(281).waitFor({state: "attached"});
  assert.deepEqual(await lectures.evaluateAll(nodes => nodes.map(a => a.pathname)), links);
  const uploads = [
    ["esoterica", 532],
    ["religion-for-breakfast", 391],
    ["lets-talk-religion", 471],
  ];
  for (const [slug, count] of uploads) {
    const snapshot = require("../public/" + slug + ".json");
    const expected = snapshot.videos.map(row => "/post/iv:" + row.videoId);
    assert.equal(expected.length, count);
    assert.equal(new Set(expected).size, count);
    await click("nav [href='#channels']");
    await click(".channel-row .name[href='#channel/" + slug + "']");
    await p.locator("article .permalink").nth(count - 1).waitFor({state: "attached"});
    assert.deepEqual(await p.locator("article .permalink").evaluateAll(nodes => nodes.map(a => a.pathname)), expected);
    assert.equal(await p.locator("#title").innerText(), snapshot.author);
    await click(".channel-row [data-action=follow]");
    links.push(...expected);
  }
  await p.goto(new URL("#following", app).href);
  await p.locator("article .permalink").nth(links.length - 1).waitFor({state: "attached", timeout: 15000});
  assert.deepEqual(await p.locator("article .permalink").evaluateAll(nodes => nodes.map(a => a.pathname)), links);
  assert.deepEqual(errors, []);
}

(async () => {
  const b = await chromium.launch();
  try {
    await check(await b.newPage());
    console.log(
      "Mixed feed, provider routing, override, outage and catalog checks passed.",
    );
  } finally {
    await b.close();
  }
})().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
