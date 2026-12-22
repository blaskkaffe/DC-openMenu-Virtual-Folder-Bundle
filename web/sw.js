// Keeps the app itself for use without a connection: the newest version from the network, the kept one when there is none.
const CACHE = "card-manager-1";
self.addEventListener("install", () => self.skipWaiting());
self.addEventListener("activate", (e) => e.waitUntil(self.clients.claim()));
self.addEventListener("fetch", (e) => {
  const url = new URL(e.request.url);
  if (e.request.method !== "GET" || url.origin !== location.origin) return;
  e.respondWith((async () => {
    const cache = await caches.open(CACHE);
    try {
      const r = await fetch(e.request);
      if (r.ok && !url.pathname.includes("/art/")) e.waitUntil(cache.put(e.request, r.clone()));
      return r;
    } catch (error) {
      const kept = await cache.match(e.request);
      if (kept) return kept;
      throw error;
    }
  })());
});
