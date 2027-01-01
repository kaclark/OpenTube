// Live check using a temporary Chromium profile and a real service worker.
const { chromium } = require("playwright");
const assert = require("node:assert/strict");
const site = process.env.OPENTUBE_URL || "http://127.0.0.1:8881";

(async () => {
  const browser = await chromium.launch();
  try {
    const context = await browser.newContext({ viewport: { width: 390, height: 844 } });
    const page = await context.newPage();
    page.setDefaultTimeout(20000);
    const devtools = await context.newCDPSession(page);
    await devtools.send("Page.enable");
    const errors = [];
    page.on("pageerror", error => errors.push(error.message));
    const click = selector => page.locator(selector).first().click();
    const titles = () => page.locator("article .title").allTextContents();
    await page.goto(new URL("#latest", site).href);
    await page.locator("article").first().waitFor();
    await page.waitForFunction(() => !!navigator.serviceWorker.controller);
    const manifest = await devtools.send("Page.getAppManifest");
    assert.deepEqual(manifest.errors, []);
    assert.equal(JSON.parse(manifest.data).display, "standalone");
    assert.deepEqual((await devtools.send("Page.getInstallabilityErrors")).installabilityErrors, []);
    const listings = await titles();
    await click("article .save");
    await click("nav [data-action=settings]");
    await page.locator("dialog [data-action=install]").waitFor();
    await page.keyboard.press("Escape");

    const entries = await page.evaluate(async () => {
      const result = [];
      for (const key of await caches.keys())
        for (const req of await (await caches.open(key)).keys())
          result.push(new URL(req.url).pathname);
      return result;
    });
    assert(entries.some(key => key.endsWith(".wasm")));
    assert(!entries.some(key => key === "/config" || key === "/subscriptions" || key.includes("/api/")));
    await context.setOffline(true);
    const navigation = await page.reload();
    assert(navigation.fromServiceWorker());
    await page.locator("#offline").waitFor();
    await page.locator("article").first().waitFor();
    assert.deepEqual(await titles(), listings.slice(0, 50));
    await click("article .media button");
    await page.getByText("Connect to the internet to play this video.").waitFor();
    assert.equal(await page.locator("video,iframe").count(), 0);
    await click("nav [href='#bookmarks']");
    await page.locator("#title:has-text('Bookmarks')").waitFor();
    await page.locator(".save.selected").waitFor();
    assert.deepEqual(await titles(), [listings[0]]);
    await click(".permalink");
    await page.waitForURL("**/post/**");
    await page.locator("#title:has-text('Post')").waitFor();
    assert.deepEqual(await titles(), [listings[0]]);
    await page.reload();
    await page.locator("#offline").waitFor();
    await page.locator("article").waitFor();
    assert.deepEqual(await titles(), [listings[0]]);
    if (await page.locator(".source-info").count()) {
      await click("nav [href='#channels']");
      await click(".channel-row .name[href='#channel/esoterica']");
      await page.locator("article").nth(531).waitFor({state: "attached"});
    }
    await click("nav [href='#latest']");
    await page.locator(".tabs [href='#latest']").waitFor();
    const live = page.waitForResponse(res => new URL(res.url()).pathname === "/api/v1/videos" && res.ok());
    await context.setOffline(false);
    await page.locator("#offline").waitFor({state: "hidden"});
    await live;
    await page.locator("article .save.selected").waitFor();
    assert.deepEqual(errors, []);
    console.log("Installability, offline reload, saved posts, catalogs and live reconnection passed.");
  } finally {
    await browser.close();
  }
})().catch(error => {
  console.error(error);
  process.exitCode = 1;
});
