// Exercise the published asset paths, including a failed Wasm download and retry.
const { chromium } = require("playwright");
const assert = require("node:assert/strict");

(async () => {
  const browser = await chromium.launch();
  try {
    const page = await browser.newPage();
    page.setDefaultTimeout(7000);
    const base = process.env.OPENTUBE_URL || "http://127.0.0.1:8881";
    const assets = new Set();
    page.on("request", req => {
      const url = new URL(req.url());
      if (url.origin === new URL(base).origin && /\.(css|js|wasm)$/.test(url.pathname))
        assets.add(url.pathname);
    });
    await page.route("**/*.wasm", route => route.fulfill({
      contentType: "application/wasm",
      body: "broken download"
    }));
    await page.route("**/subscriptions", route => route.fulfill({json: []}));
    await page.route("**/api/v1/**", route => route.fulfill({
      headers: {"access-control-allow-origin": "*"},
      json: route.request().url().includes("video-channels") ? {data:[],total:0} :
        route.request().url().includes("/videos?") ? {data:[{
          uuid:"33f4aec6-f079-4986-bbed-111111111111",
          name:"Test post", publishedAt:"2026-01-02T12:00:00Z",
          channel:{displayName:"Test",name:"test",id:1}
        }],total:1} : []
    }));
    await page.goto(new URL("#latest", base).href);
    await page.locator("#startup button").waitFor();
    await page.unroute("**/*.wasm");
    await page.locator("#startup button").click();
    await page.locator("article").first().waitFor();
    await page.reload();
    await page.locator("article").first().waitFor();
    const script = await page.locator("script[src^='ot-']").getAttribute("src");
    assert.match(script, /^ot-[a-f0-9]{16}\.js$/);
    for (const ext of ["js", "wasm", "css"]) {
      assert(assets.has("/" + script.replace(/js$/, ext)), "mismatched " + ext);
    }
    console.log("Versioned startup assets, recovery and reload passed.");
  } finally {
    await browser.close();
  }
})().catch(error => {console.error(error); process.exitCode = 1;});
