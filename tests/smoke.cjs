// Public, read-only integration checks. Use a fresh browser context for all local actions.
const { chromium } = require("playwright");
const assert = require("node:assert/strict");

async function check(page) {
  const errors = [];
  page.on("pageerror", (error) => errors.push(error.message));
  page.setDefaultTimeout(10000);
  const click = (selector) => page.locator(selector).first().click();
  const wait = (selector) => page.locator(selector).first().waitFor();
  const navigate = async (hash) => {
    await click(`a[href="#${hash}"]:visible`);
    await page.waitForURL(`**/#${hash}`);
    await wait(`[aria-current][href="#${hash}"]`);
  };
  const base = process.env.OPENTUBE_URL || "http://127.0.0.1:8881";
  await page.goto(base);
  await wait("article");
  await wait("#suggestions button");
  const peer = page.locator("article:not(:has(.source))").first();
  const title = await peer.locator(".title").innerText();
  await peer.locator(".save").click();
  await peer.locator(".like").click();
  await peer.locator("[data-action=more]").click();
  await click("dialog [data-action=follow]");
  await page.reload();
  await wait(".save.selected");
  await wait(".like.selected");
  await navigate("following");
  await wait("article");
  await navigate("bookmarks");
  assert.equal(await page.locator(".title").innerText(), title);
  await navigate("likes");
  await click(".like");
  await wait(".status h2");
  await navigate("channels");
  await click(".channel-row .name");
  await wait("article");
  await click("[data-action=comments]");
  await wait("#comments p, #comments .comment");
  assert.doesNotMatch(
    await page.locator("#comments").innerText(),
    /Unable to load/,
  );
  await page.keyboard.press("Escape");
  const postTitle = await page.locator(".title").first().innerText();
  const postURL = await page.locator(".permalink").first().evaluate(a => a.href);
  // Capture share requests without modifying a real clipboard or opening a share sheet.
  await page.evaluate(() => {
    Object.defineProperty(navigator, "clipboard", {
      value: { writeText: async text => { window.copiedLink = text; } },
    });
    Object.defineProperty(navigator, "share", {
      value: async payload => { window.sharedPost = payload; },
    });
  });
  await click("[data-action=share]");
  const publicURL = await page.locator("dialog a[href*='/videos/watch/']").getAttribute("href");
  assert.equal(new URL(postURL).pathname, "/post/" + publicURL.split("/").pop());
  await click("dialog [data-action=copy-post]");
  assert.equal(await page.evaluate(() => window.copiedLink), postURL);
  await click("[data-action=share]");
  await click("dialog [data-action=copy]");
  assert.equal(await page.evaluate(() => window.copiedLink), publicURL);
  await click("[data-action=share]");
  await click("dialog [data-action=native-share]");
  const shared = await page.evaluate(() => window.sharedPost);
  assert.equal(shared.title, postTitle);
  if (["127.0.0.1", "localhost", "[::1]"].includes(new URL(base).hostname))
    assert.equal(shared.url, publicURL);
  else
    assert.equal(shared.url, postURL);
  await page.goto(new URL("#" + new URL(postURL).pathname.slice(1), base).href);
  await page.waitForURL(postURL);
  await wait("article");
  await page.reload();
  assert.equal(await page.locator('meta[property="og:title"]').getAttribute("content"), postTitle);
  assert.equal(await page.locator('meta[name="twitter:card"]').getAttribute("content"), "summary_large_image");
  await page.goto(postURL);
  await page.reload();
  await wait("article");
  assert.equal(await page.locator(".title").innerText(), postTitle);
  await page.goto(new URL("#post/invalid", base).href);
  await wait(".status:has-text('Post unavailable')");
  await navigate("explore");
  await wait("article");
  await navigate("popular");
  await wait("article");
  await navigate("live");
  await wait(".post, .status:has-text('No live streams')");
  await navigate("latest");
  await navigate("trending");
  await wait("article");
  await page.locator("#query").fill(
    title
      .split(/\s+/)
      .slice(0, 2)
      .join(" ")
      .replace(/[^\p{L}\d ]/gu, ""),
  );
  await page.locator("#query").press("Enter");
  await page.waitForURL("**/#search/**");
  await wait("article");
  await click(".media button");
  await wait(".media video, .media iframe");
  const video = (await page.locator(".media iframe").count())
    ? page.frameLocator(".media iframe").locator("video")
    : page.locator(".media video");
  const handle = await video.first().elementHandle({ timeout: 20000 });
  await handle
    .ownerFrame()
    .then((frame) =>
      frame.waitForFunction((v) => v.currentTime > 0.25 && !v.paused, handle, {
        timeout: 20000,
      }),
    );
  await page.keyboard.press("t");
  await wait(".player.theatre");
  assert.deepEqual(await page.locator(".media video, .media iframe").boundingBox(),
    { x: 0, y: 0, ...page.viewportSize() });
  assert.equal(await page.evaluate(() => document.fullscreenElement), null);
  await click("[data-action=theatre]");
  assert(await handle.evaluate(v => v.isConnected && !v.paused && v.currentTime > 0.25));
  await navigate("history");
  await wait("article");
  await click("[data-action=clear]");
  await click("[data-action=confirm]");
  await wait(".status h2");
  await page.setViewportSize({ width: 375, height: 800 });
  await navigate("latest");
  await wait("article");
  assert(
    await page.evaluate(
      () => document.documentElement.scrollWidth <= innerWidth,
    ),
  );
  await page.keyboard.press("/");
  await page.locator("dialog input").fill("zzNoResultszz096439113");
  await page.locator("dialog input").press("Enter");
  await wait(".status:has-text('No matching videos')");
  assert.deepEqual(errors, []);
}

(async () => {
  const browser = await chromium.launch();
  try {
    await check(await browser.newPage());
    console.log("OpenTube browser checks passed.");
  } finally {
    await browser.close();
  }
})().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
