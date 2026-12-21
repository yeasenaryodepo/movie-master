import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import feedback from './api/feedback.mjs';
import download from './api/download.mjs';
import { redisFixture } from './redis_fixture.mjs';

test('feedback: private email, moderation, replies, authorization, brute-force lockout, pagination and caching', async () => {
  const originalFetch = globalThis.fetch;
  const originalEnv = { ...process.env };
  process.env.FEEDBACK_KV_REST_API_URL = 'https://redis.fixture///';
  process.env.FEEDBACK_KV_REST_API_TOKEN = 'test-storage-token';
  process.env.FEEDBACK_ADMIN_PASSWORD = 'test-creator-password';
  const store = redisFixture();
  globalThis.fetch = async (url, options) => {
    assert.match(String(url), /^https:\/\/redis\.fixture\/(pipeline|multi-exec)$/);
    assert.equal(options.headers.Authorization, 'Bearer test-storage-token');
    return Response.json(store(JSON.parse(options.body)));
  };
  const call = (method = 'GET', body, admin = false, origin = 'https://moviemaster.test', ip = '127.0.0.1, 10.0.0.1', extraQuery = '', password = 'test-creator-password') => feedback.fetch(new Request(`https://moviemaster.test/api/feedback${admin ? `?admin=1${extraQuery}` : extraQuery}`, {
    method,
    headers: { 'Content-Type': 'application/json', origin, 'x-vercel-forwarded-for': ip, ...(admin ? { Authorization: `Bearer ${password}` } : {}) },
    ...(body === undefined ? {} : { body: JSON.stringify(body) })
  }));
  try {
    const message = { name: 'Çağrı', email: 'private@example.com', message: '<script>alert(1)</script> Can you add this feature?' };
    assert.equal((await call('POST', message, false, 'https://elsewhere.test')).status, 403);
    assert.equal((await call('POST', { ...message, email: 'wrong' })).status, 400);
    assert.equal((await call('POST', { ...message, website: 'spam.test' })).status, 202);
    const initialPublic = await call();
    assert.match(initialPublic.headers.get('cache-control') || '', /s-maxage=15/);
    assert.deepEqual((await initialPublic.json()).comments, []);
    assert.equal((await call('POST', message)).status, 202);
    /* Spoofing trailing X-Forwarded-For entries cannot bypass per-IP rate limiting. */
    assert.equal((await call('POST', message, false, 'https://moviemaster.test', '127.0.0.1, 198.51.100.9')).status, 429);
    assert.deepEqual((await (await call()).json()).comments, []);
    assert.equal((await feedback.fetch(new Request('https://moviemaster.test/api/feedback?admin=1'))).status, 401);
    const adminResp = await call('GET', undefined, true);
    assert.equal(adminResp.headers.get('cache-control'), 'no-store');
    const pending = (await adminResp.json()).comments;
    assert.equal(pending.length, 1); assert.equal(pending[0].email, message.email); assert.equal(pending[0].approved, false);
    const id = pending[0].id;
    assert.equal((await call('PATCH', { id, action: 'approve' })).status, 401);
    assert.equal((await call('PATCH', { id, action: 'approve' }, true)).status, 200);
    let publicData = await (await call()).json();
    assert.equal(publicData.comments.length, 1); assert.ok(!JSON.stringify(publicData).includes(message.email));
    assert.equal(publicData.comments[0].message, message.message);
    assert.equal((await call('PATCH', { id, action: 'reply', reply: 'Bad\u0000control' }, true)).status, 400);
    assert.equal((await call('PATCH', { id, action: 'reply', reply: 'Thanks! I’m looking into it.' }, true)).status, 200);
    publicData = await (await call()).json();
    assert.equal(publicData.comments[0].reply.message, 'Thanks! I’m looking into it.');
    assert.equal((await call('PATCH', { id, action: 'delete' }, true)).status, 200);
    assert.deepEqual((await (await call()).json()).comments, []);
    assert.equal((await call('PATCH', { id, action: 'approve' }, true)).status, 404);

    /* Admin brute-force lockout: 5 bad passwords -> 401, 6th -> 429, then even valid password on that IP -> 429. */
    for (let attempt = 1; attempt <= 5; attempt++) {
      assert.equal((await call('GET', undefined, true, 'https://moviemaster.test', '203.0.113.77', '', `wrong-${attempt}`)).status, 401);
    }
    assert.equal((await call('GET', undefined, true, 'https://moviemaster.test', '203.0.113.77', '', 'wrong-6')).status, 429);
    assert.equal((await call('GET', undefined, true, 'https://moviemaster.test', '203.0.113.77', '', 'test-creator-password')).status, 429);
    /* Legitimate creator on a clean IP remains unaffected. */
    assert.equal((await call('GET', undefined, true, 'https://moviemaster.test', '198.51.100.42')).status, 200);

    /* Admin pagination reaches messages past the initial 50 window so no record/email is stranded. */
    for (let i = 0; i < 55; i++) {
      assert.equal((await call('POST', { name: `User ${i}`, email: `u${i}@example.com`, message: `Message number ${i}` }, false, 'https://moviemaster.test', `10.99.0.${i}`)).status, 202);
    }
    const page1 = await (await call('GET', undefined, true, 'https://moviemaster.test', '198.51.100.42')).json();
    assert.equal(page1.comments.length, 50);
    assert.equal(page1.hasMore, true);
    const page2 = await (await call('GET', undefined, true, 'https://moviemaster.test', '198.51.100.42', '&offset=50')).json();
    assert.equal(page2.comments.length, 5);
    assert.equal(page2.hasMore, false);

    globalThis.fetch = async () => { throw new Error('Storage down'); };
    assert.equal((await call()).status, 503);
    delete process.env.FEEDBACK_KV_REST_API_TOKEN;
    assert.equal((await call()).status, 503);
  } finally {
    globalThis.fetch = originalFetch;
    for (const key of Object.keys(process.env)) if (!(key in originalEnv)) delete process.env[key];
    Object.assign(process.env, originalEnv);
  }
});

test('downloads select the latest platform asset, forward GITHUB_TOKEN and never cache degraded fallbacks', async () => {
  const originalFetch = globalThis.fetch;
  const originalToken = process.env.GITHUB_TOKEN;
  const base = 'https://github.com/yeasenaryodepo/movie-master/releases/download/v9.9.9/';
  try {
    process.env.GITHUB_TOKEN = 'ghp_test_token';
    globalThis.fetch = async (_url, options) => {
      assert.equal(options.headers.Authorization, 'Bearer ghp_test_token');
      return Response.json({ assets: ['Movie-Master-9.9.9-AppleSilicon.dmg', 'Movie-Master-9.9.9-DOS-Windows.zip', 'SHA256.txt'].map(name => ({ name, browser_download_url: base + name })) });
    };
    for (const [platform, file] of [['mac', 'Movie-Master-9.9.9-AppleSilicon.dmg'], ['windows', 'Movie-Master-9.9.9-DOS-Windows.zip'], ['checksums', 'SHA256.txt']]) {
      const result = await download.fetch(new Request(`https://moviemaster.test/api/download?platform=${platform}`));
      assert.equal(result.status, 307);
      assert.equal(result.headers.get('location'), base + file);
      assert.match(result.headers.get('cache-control') || '', /s-maxage=300/);
    }
    assert.equal((await download.fetch(new Request('https://moviemaster.test/api/download?platform=nope'))).status, 400);
    globalThis.fetch = async () => new Response('rate limit', { status: 403 });
    const degraded = await download.fetch(new Request('https://moviemaster.test/api/download?platform=mac'));
    assert.equal(degraded.headers.get('location'), 'https://github.com/yeasenaryodepo/movie-master/releases/latest');
    assert.equal(degraded.headers.get('cache-control'), 'no-store');
  } finally {
    globalThis.fetch = originalFetch;
    if (originalToken === undefined) delete process.env.GITHUB_TOKEN; else process.env.GITHUB_TOKEN = originalToken;
  }
});

test('vercel.json enforces strict CSP and anti-clickjacking headers', () => {
  const config = JSON.parse(readFileSync(new URL('./vercel.json', import.meta.url), 'utf8'));
  const map = Object.fromEntries((config.headers?.[0]?.headers || []).map(h => [h.key.toLowerCase(), h.value]));
  assert.equal(map['x-frame-options'], 'DENY');
  assert.equal(map['x-content-type-options'], 'nosniff');
  assert.ok(map['content-security-policy']?.includes("default-src 'self'"));
  assert.ok(map['content-security-policy']?.includes("frame-ancestors 'none'"));
  assert.ok(!map['content-security-policy']?.includes('unsafe-inline'));
  assert.ok(!map['content-security-policy']?.includes('unsafe-eval'));
});
