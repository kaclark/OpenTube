// Simulate the projected subscription cache and a channel with a long continuation.
const assert = require("node:assert/strict");
const {chromium} = require("playwright");
const app = process.env.OPENTUBE_URL || "http://127.0.0.1:8881";
const peer = "https://peer.example.org", iv = "https://iv.example.org";
const videos = Array.from({length: 68}, (_, i) => ({
  videoId: "sample" + String(i).padStart(5,"0"),
  title: "Video " + i, published: 1760000000 - i * 60, lengthSeconds: 120,
  authorId: "UC" + (i % 2), author: "Channel " + (i % 2)
}));
const cursor = "a+b/=".repeat(900);

(async () => {
  const browser = await chromium.launch();
  try {
    const p = await browser.newPage({serviceWorkers:"block"});
    p.setDefaultTimeout(6000);
    let loads = 0;
    const errors = [];
    p.on("pageerror", e => errors.push(e.message));
    await p.route("**/*", route => {
      const url = new URL(route.request().url());
      const json = data => route.fulfill({json:data,headers:{"access-control-allow-origin":"*"}});
      if (url.origin === new URL(app).origin) {
        if (url.pathname === "/config") return json({peertube:peer, invidious:iv});
        if (url.pathname === "/subscriptions") {
          loads++;
          return json({updated:1760100000, videos});
        }
        return route.continue();
      }
      if (url.origin === peer) return json({data:[],total:0});
      if (url.pathname.startsWith("/vi/")) return route.fulfill({path:"public/night.svg"});
      if (url.pathname.startsWith("/api/v1/channels/")) {
        const token = url.searchParams.get("continuation");
        if (!token) return json({videos:videos.slice(0,2), continuation:cursor});
        assert.equal(token,cursor);
        return json({videos:videos.slice(1,3)});
      }
      return json([videos[0]]);
    });
    const click = selector => p.locator(selector).first().click();
    const more = "[data-action=morepage]";
    await p.goto(app + "/#subscriptions");
    await p.locator(".sub-info:has-text('68 videos')").waitFor();
    assert.equal(await p.locator("article").count(),30);
    await click(more);
    await click(more);
    assert.equal(await p.locator(more).count(),0);
    assert.equal(loads,1);
    assert.deepEqual(await p.locator("article .title").allTextContents(), videos.map(v=>v.title));
    await click("#tabs [href='#subscription-channels']");
    await p.locator(".channel-row").nth(1).waitFor();
    assert.equal(await p.locator(".channel-row").count(),2);
    await click(".channel-row [data-action=follow]");
    await p.reload();
    await p.locator(".sub-info:has-text('Following on this device · 1')").waitFor();
    await click(".sub-info [href='#following']");
    await click(more);
    await p.locator(".caught").waitFor();
    assert.equal(await p.locator("article").count(),34);
    await click("#tools [href='#subscription-channels']");
    await click(".channel-row .name");
    await click(more);
    await p.locator("article").nth(2).waitFor();
    assert.equal(await p.locator("article").count(),3);
    assert.equal(await p.locator(more).count(),0);
    await p.setViewportSize({width:375,height:800});
    await click("nav [href='#subscriptions']");
    await click("#tabs [href='#subscription-channels']");
    await p.locator(".channel-row").nth(2).waitFor();
    await click(".channel-row [data-action=follow]");
    assert.equal(await p.locator(".channel-row").count(),2);
    assert(await p.evaluate(()=>document.documentElement.scrollWidth === innerWidth));
    assert.deepEqual(errors,[]);
    console.log("Subscriptions, saved follows, pagination, deduplication and mobile layout passed.");
  } finally { await browser.close(); }
})().catch(e=>{console.error(e);process.exitCode=1});
