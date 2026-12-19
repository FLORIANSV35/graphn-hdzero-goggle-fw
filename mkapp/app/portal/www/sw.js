// Service worker of the web app. It only makes the page installable where the browser asks for one
// (Chrome, once it treats the goggle's address as secure): it caches nothing and answers nothing itself,
// so videos, ranges, downloads and the CGIs go to the goggle exactly as without it.
self.addEventListener('install', function () { self.skipWaiting(); });
self.addEventListener('activate', function (e) { e.waitUntil(self.clients.claim()); });
self.addEventListener('fetch', function () { /* no respondWith: the browser does its normal request */ });
