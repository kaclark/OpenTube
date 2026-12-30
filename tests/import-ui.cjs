// Browser flow with test accounts and a simulated uploader. No public posts.
const {chromium} = require("playwright");
const assert = require("node:assert/strict");

(async () => {
  const b = await chromium.launch();
  try {
    const p = await b.newPage({serviceWorkers:"block"});
    p.setDefaultTimeout(7000);
    const app = process.env.OPENTUBE_URL || "http://127.0.0.1:8881";
    const peer = "https://peer.example.org";
    const iv = "https://iv.example.org";
    const errors = [], posts = [];
    p.on("pageerror", e => errors.push(e.message));
    await p.route("**/*", route => {
      const req = route.request();
      const url = new URL(req.url());
      const json = (body, status = 200) => route.fulfill({json:body, status, headers:{"access-control-allow-origin":"*"}});
      if (url.origin === new URL(app).origin) {
        switch (url.pathname) {
          case "/config": return json({peertube:peer, invidious:iv, imports:true});
          case "/subscriptions": return json([]);
          case "/imports":
            if (req.headers().authorization !== "Bearer owner-token") return json({},403);
            if (req.postData() === "session") return json({state:"idle"});
            if (req.postData() === "status") return json({state:"published", link:"/w/abcdefghijk"});
            posts.push(req.postData());
            return json({state:"downloading"},202);
        }
        return route.continue();
      }
      if (url.origin === peer) {
        if (url.pathname.endsWith("/oauth-clients/local")) return json({client_id:"test",client_secret:"test"});
        if (url.pathname.endsWith("/users/token")) {
          const body = new URLSearchParams(req.postData());
          assert.equal(body.get("password"),"sample");
          return json({access_token:body.get("username")+"-token"});
        }
        return json({total:0,data:[]});
      }
      if (url.origin === iv && url.pathname.startsWith("/vi/")) return route.fulfill({path:"public/night.svg"});
      if (url.origin === iv) return json([{videoId:"abc12345678",title:"Example",author:"Channel",authorId:"UCsome"}]);
      return route.abort();
    });
    await p.goto(app);
    const action = a => p.locator("[data-action="+a+"]").first().click();
    await p.locator("article").waitFor();
    assert.equal(await p.locator("[data-action=import]").count(),0);
    await action("settings");
    await action("login");
    for (const user of ["other","owner"]) {
      await p.fill("[name=username]", user);
      await p.fill("[name=password]", "sample");
      await p.click("#owner-login button");
      if (user === "other") {
        await p.locator("#login-error").waitFor();
        assert.equal(await p.locator("[data-action=import]").count(),0);
      }
    }
    await action("import");
    assert.deepEqual(posts,[]);
    await action("publish");
    await p.locator("#import-status:has-text('Downloading')").waitFor();
    await p.locator("#import-status a").waitFor({timeout:10000});
    assert.equal(await p.locator("#import-status a").getAttribute("href"),peer+"/w/abcdefghijk");
    assert.deepEqual(posts,["abc12345678"]);
    assert(!await p.evaluate(()=>JSON.stringify([localStorage,sessionStorage]).includes("owner-token")));
    await action("settings");
    await action("logout");
    assert.equal(await p.locator("[data-action=import]").count(),0);
    assert.deepEqual(errors,[]);
    console.log("Guest, wrong account, owner import, progress, link and sign-out passed.");
  } finally {
    await b.close();
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
