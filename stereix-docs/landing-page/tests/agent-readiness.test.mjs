import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import test from 'node:test';
import { fileURLToPath } from 'node:url';

import {
  MARKDOWN_PAGES,
  appendVary,
  buildNotFoundMarkdown,
  normalizePageRoute,
  prefersMarkdown,
} from '../functions/_lib/agent-markdown.js';
import { onRequest } from '../functions/_middleware.js';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const PUBLIC_DIR = path.resolve(__dirname, '../public');

function readPublic(relPath) {
  return fs.readFileSync(path.join(PUBLIC_DIR, relPath), 'utf8');
}

function stripNonContent(html) {
  return html
    .replace(/<script\b[\s\S]*?<\/script>/gi, ' ')
    .replace(/<style\b[\s\S]*?<\/style>/gi, ' ')
    .replace(/<svg\b[\s\S]*?<\/svg>/gi, ' ')
    .replace(/<!--[\s\S]*?-->/g, ' ')
    .replace(/<[^>]+>/g, ' ')
    .replace(/\s+/g, ' ')
    .trim();
}

function extractHeadings(html) {
  const withoutScripts = html
    .replace(/<script\b[\s\S]*?<\/script>/gi, '')
    .replace(/<style\b[\s\S]*?<\/style>/gi, '');
  const headings = [];
  const regex = /<h([1-6])\b[^>]*>([\s\S]*?)<\/h\1>/gi;
  let match;
  while ((match = regex.exec(withoutScripts)) !== null) {
    const level = Number(match[1]);
    const text = match[2].replace(/<[^>]+>/g, ' ').replace(/\s+/g, ' ').trim();
    headings.push({ level, text });
  }
  return headings;
}

function extractJsonLd(html) {
  const blocks = [];
  const regex = /<script\s+type=["']application\/ld\+json["'][^>]*>([\s\S]*?)<\/script>/gi;
  let match;
  while ((match = regex.exec(html)) !== null) {
    blocks.push(JSON.parse(match[1]));
  }
  return blocks;
}

function flattenEntities(node, out = []) {
  if (!node || typeof node !== 'object') return out;
  if (Array.isArray(node)) {
    for (const item of node) flattenEntities(item, out);
    return out;
  }
  if (node['@type']) {
    out.push(node);
  }
  for (const value of Object.values(node)) {
    if (value && typeof value === 'object') {
      flattenEntities(value, out);
    }
  }
  return out;
}

test('prefersMarkdown respects RFC 9110 quality weights and ignores wildcards', () => {
  assert.equal(prefersMarkdown('text/markdown'), true);
  assert.equal(prefersMarkdown('text/markdown; charset=utf-8'), true);
  assert.equal(prefersMarkdown('text/markdown, text/html;q=0.9'), true);
  assert.equal(prefersMarkdown('text/markdown;q=0.8, text/html;q=0.8'), true);
  assert.equal(prefersMarkdown('text/html, text/markdown;q=0.9'), false);
  assert.equal(prefersMarkdown('text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8'), false);
  assert.equal(prefersMarkdown('*/*'), false);
  assert.equal(prefersMarkdown('text/*'), false);
  assert.equal(prefersMarkdown('text/markdown;q=0'), false);
  assert.equal(prefersMarkdown('text/markdown;q=invalid'), false);
  assert.equal(prefersMarkdown(''), false);
  assert.equal(prefersMarkdown(null), false);
});

test('appendVary deduplicates tokens and preserves wildcard', () => {
  const h1 = new Headers();
  appendVary(h1, 'Accept');
  assert.equal(h1.get('vary'), 'Accept');

  const h2 = new Headers({ Vary: 'Accept-Encoding' });
  appendVary(h2, 'Accept');
  assert.equal(h2.get('vary'), 'Accept-Encoding, Accept');

  const h3 = new Headers({ Vary: 'accept, Accept-Encoding' });
  appendVary(h3, 'Accept');
  assert.equal(h3.get('vary'), 'accept, Accept-Encoding');

  const h4 = new Headers({ Vary: '*' });
  appendVary(h4, 'Accept');
  assert.equal(h4.get('vary'), '*');
});

test('normalizePageRoute maps canonical, trailing-slash, and .html routes only', () => {
  assert.equal(normalizePageRoute('/'), '/');
  assert.equal(normalizePageRoute('/index.html'), '/');
  assert.equal(normalizePageRoute('/about'), '/about');
  assert.equal(normalizePageRoute('/about/'), '/about');
  assert.equal(normalizePageRoute('/about.html'), '/about');
  assert.equal(normalizePageRoute('/contact'), '/contact');
  assert.equal(normalizePageRoute('/privacy'), '/privacy');
  assert.equal(normalizePageRoute('/llms.txt'), null);
  assert.equal(normalizePageRoute('/agents.md'), null);
  assert.equal(normalizePageRoute('/admin'), null);
  assert.equal(normalizePageRoute('/api/waitlist'), null);
  assert.equal(normalizePageRoute('/__ora-404-probe-s0fxf7mr'), null);
});

test('middleware negotiates Markdown and Vary: Accept on /, /docs, /developers, /cli, /about, /contact, /privacy', async () => {
  for (const route of ['/', '/docs', '/developers', '/cli', '/about', '/about/', '/about.html', '/contact', '/privacy']) {
    const htmlBody = `<html><body><h1>${route}</h1></body></html>`;
    const mdReq = new Request(`https://stereix-engine.pages.dev${route}`, {
      headers: { Accept: 'text/markdown' },
    });
    const mdRes = await onRequest({
      request: mdReq,
      next: async () => new Response(htmlBody, { status: 200, headers: { 'Content-Type': 'text/html; charset=utf-8' } }),
    });
    assert.equal(mdRes.status, 200);
    assert.equal(mdRes.headers.get('content-type'), 'text/markdown; charset=utf-8');
    assert.match(mdRes.headers.get('vary') || '', /\bAccept\b/i);
    const mdText = await mdRes.text();
    assert.ok(mdText.length > 200, `Expected non-empty markdown for ${route}`);
    assert.match(mdText, /^# /);

    const htmlReq = new Request(`https://stereix-engine.pages.dev${route}`, {
      headers: { Accept: 'text/html,application/xhtml+xml,*/*;q=0.8' },
    });
    const htmlRes = await onRequest({
      request: htmlReq,
      next: async () => new Response(htmlBody, { status: 200, headers: { 'Content-Type': 'text/html; charset=utf-8' } }),
    });
    assert.equal(htmlRes.status, 200);
    assert.equal(htmlRes.headers.get('content-type'), 'text/html; charset=utf-8');
    assert.match(htmlRes.headers.get('vary') || '', /\bAccept\b/i);
    assert.equal(await htmlRes.text(), htmlBody);
  }
});

test('middleware supports HEAD requests with Accept: text/markdown without a body', async () => {
  const res = await onRequest({
    request: new Request('https://stereix-engine.pages.dev/', {
      method: 'HEAD',
      headers: { Accept: 'text/markdown' },
    }),
    next: async () => new Response(null, { status: 200, headers: { 'Content-Type': 'text/html; charset=utf-8' } }),
  });
  assert.equal(res.status, 200);
  assert.equal(res.headers.get('content-type'), 'text/markdown; charset=utf-8');
  assert.match(res.headers.get('vary') || '', /\bAccept\b/i);
  assert.equal(await res.text(), '');
});

test('middleware serves Markdown 404 with links when Accept: text/markdown and HTML 404 otherwise', async () => {
  const probePath = '/__ora-404-probe-s0fxf7mr';
  const html404 = '<html><body><h1>404</h1></body></html>';

  const mdRes = await onRequest({
    request: new Request(`https://stereix-engine.pages.dev${probePath}`, {
      headers: { Accept: 'text/markdown' },
    }),
    next: async () => new Response(html404, { status: 404, headers: { 'Content-Type': 'text/html; charset=utf-8' } }),
  });
  assert.equal(mdRes.status, 404);
  assert.equal(mdRes.headers.get('content-type'), 'text/markdown; charset=utf-8');
  assert.match(mdRes.headers.get('vary') || '', /\bAccept\b/i);
  const mdBody = await mdRes.text();
  assert.ok(mdBody.length >= 20);
  assert.match(mdBody, /404 Not Found/i);
  assert.match(mdBody, /https:\/\/stereix-engine\.pages\.dev\/llms\.txt/);
  assert.match(mdBody, /https:\/\/stereix-engine\.pages\.dev\/sitemap\.xml/);
  assert.match(mdBody, /https:\/\/github\.com\/sathishssj3\/Stereix-Engine/);

  const htmlRes = await onRequest({
    request: new Request(`https://stereix-engine.pages.dev${probePath}`, {
      headers: { Accept: 'text/html' },
    }),
    next: async () => new Response(html404, { status: 404, headers: { 'Content-Type': 'text/html; charset=utf-8' } }),
  });
  assert.equal(htmlRes.status, 404);
  assert.equal(htmlRes.headers.get('content-type'), 'text/html; charset=utf-8');
  assert.match(htmlRes.headers.get('vary') || '', /\bAccept\b/i);
  assert.equal(await htmlRes.text(), html404);

  const sanitized = buildNotFoundMarkdown('/bad\r\npath`test');
  assert.ok(!sanitized.includes('\r'));
  assert.ok(sanitized.includes("'/badpath'test") === false);
});

test('middleware passes through API, machine-readable static files, and preserves legacy host 301', async () => {
  for (const passthroughPath of ['/api/waitlist', '/llms.txt', '/agents.md', '/robots.txt', '/sitemap.xml', '/admin']) {
    const original = new Response('passthrough-ok', { status: 200, headers: { 'Content-Type': 'text/plain; charset=utf-8' } });
    const res = await onRequest({
      request: new Request(`https://stereix-engine.pages.dev${passthroughPath}`, {
        headers: { Accept: 'text/markdown' },
      }),
      next: async () => original,
    });
    assert.equal(res.status, 200);
    assert.equal(res.headers.get('content-type'), 'text/plain; charset=utf-8');
    assert.equal(await res.text(), 'passthrough-ok');
  }

  const redirectRes = await onRequest({
    request: new Request('https://nexvr-engine.pages.dev/about'),
    next: async () => new Response('should not run'),
  });
  assert.equal(redirectRes.status, 301);
  assert.equal(redirectRes.headers.get('location'), 'https://stereix-engine.pages.dev/about');
});

test('all public HTML pages have >=500 raw text chars, 1 H1, and sequential heading hierarchy', () => {
  for (const file of ['index.html', 'docs.html', 'developers.html', 'cli.html', 'about.html', 'contact.html', 'privacy.html']) {
    const html = readPublic(file);
    const plain = stripNonContent(html);
    assert.ok(plain.length >= 500, `${file} plain text too short: ${plain.length}`);

    const headings = extractHeadings(html);
    const h1s = headings.filter((h) => h.level === 1);
    assert.equal(h1s.length, 1, `${file} should have exactly 1 H1, got ${h1s.length}`);
    assert.ok(h1s[0].text.length > 0, `${file} H1 should not be empty`);

    for (let i = 1; i < headings.length; i++) {
      const prev = headings[i - 1].level;
      const curr = headings[i].level;
      assert.ok(
        curr <= prev + 1,
        `${file} skipped heading level from h${prev} ("${headings[i - 1].text}") to h${curr} ("${headings[i].text}")`
      );
    }
  }
});

test('homepage pre-renders game profiles without JS and links trust pages', () => {
  const indexHtml = readPublic('index.html');
  assert.match(indexHtml, /<title>[^<]*Stereix Engine[^<]*OpenXR[^<]*VR Injector[^<]*<\/title>/i);
  assert.match(indexHtml, /<main>/);

  for (const game of [
    'Cyberpunk 2077',
    'Elden Ring',
    'Sekiro: Shadows Die Twice',
    'Hogwarts Legacy',
    'Atomic Heart',
    'Palworld',
  ]) {
    assert.ok(indexHtml.includes(`<h3 class="d3" style="margin:0">${game}</h3>`), `Missing raw HTML card for ${game}`);
  }

  for (const href of ['/docs', '/developers', '/cli', '/openapi.json', '/about', '/contact', '/privacy', '/llms.txt']) {
    assert.ok(indexHtml.includes(`href="${href}"`), `Homepage missing link to ${href}`);
  }
  assert.ok(!indexHtml.includes('<a href="#privacyModal" class="open-privacy-link">Privacy Policy</a>'));
});

test('JSON-LD schemas are valid and complete on all public HTML pages', () => {
  const indexBlocks = extractJsonLd(readPublic('index.html'));
  assert.equal(indexBlocks.length, 1);
  const indexEntities = flattenEntities(indexBlocks);

  const websites = indexEntities.filter((e) => e['@type'] === 'WebSite');
  const orgs = indexEntities.filter((e) => e['@type'] === 'Organization');
  const apps = indexEntities.filter((e) => e['@type'] === 'SoftwareApplication');

  assert.equal(websites.length, 1);
  assert.equal(orgs.length, 1);
  assert.equal(apps.length, 1);

  const org = orgs[0];
  assert.equal(org.address?.['@type'], 'PostalAddress');
  assert.ok(org.address?.addressLocality);
  assert.ok(org.address?.addressCountry);
  assert.ok(Array.isArray(org.contactPoint) && org.contactPoint.length >= 1);
  assert.ok(org.contactPoint[0].email);
  assert.ok(org.contactPoint[0].contactType);

  const app = apps[0];
  assert.equal(app.url, 'https://stereix-engine.pages.dev/');
  assert.equal(app.author?.['@id'], 'https://stereix-engine.pages.dev/#organization');

  for (const file of ['docs.html', 'developers.html', 'cli.html', 'about.html', 'contact.html', 'privacy.html']) {
    const blocks = extractJsonLd(readPublic(file));
    assert.equal(blocks.length, 1, `${file} should have 1 JSON-LD block`);
    const entities = flattenEntities(blocks);
    const fileOrg = entities.find((e) => e['@type'] === 'Organization');
    assert.ok(fileOrg, `${file} missing Organization JSON-LD`);
    assert.equal(fileOrg.address?.['@type'], 'PostalAddress');
    assert.ok(Array.isArray(fileOrg.contactPoint) && fileOrg.contactPoint[0].email);
  }
});

test('llms.txt, agents.md, sitemap.xml, robots.txt, and _headers match protocol specs', () => {
  const llms = readPublic('llms.txt');
  assert.match(llms, /^# Stereix Engine\r?\n/);
  assert.match(llms, /\r?\n> /);
  assert.match(llms, /\r?\n## When to Use Stereix Engine\r?\n/);
  for (const url of [
    'https://stereix-engine.pages.dev/',
    'https://stereix-engine.pages.dev/docs',
    'https://stereix-engine.pages.dev/developers',
    'https://stereix-engine.pages.dev/cli',
    'https://stereix-engine.pages.dev/openapi.json',
    'https://stereix-engine.pages.dev/.well-known/api-catalog',
    'https://stereix-engine.pages.dev/about',
    'https://stereix-engine.pages.dev/contact',
    'https://stereix-engine.pages.dev/privacy',
    'https://stereix-engine.pages.dev/agents.md',
    'https://stereix-engine.pages.dev/sitemap.xml',
  ]) {
    assert.ok(llms.includes(url), `llms.txt missing ${url}`);
  }

  const agents = readPublic('agents.md');
  assert.match(agents, /^# Agent Instructions/m);
  assert.match(agents, /## When to Use Stereix Engine/);
  assert.match(agents, /## When NOT to Use Stereix Engine/);
  assert.match(agents, /Accept: text\/markdown/);

  const sitemap = readPublic('sitemap.xml');
  for (const loc of [
    '<loc>https://stereix-engine.pages.dev/</loc>',
    '<loc>https://stereix-engine.pages.dev/docs</loc>',
    '<loc>https://stereix-engine.pages.dev/developers</loc>',
    '<loc>https://stereix-engine.pages.dev/cli</loc>',
    '<loc>https://stereix-engine.pages.dev/about</loc>',
    '<loc>https://stereix-engine.pages.dev/contact</loc>',
    '<loc>https://stereix-engine.pages.dev/privacy</loc>',
  ]) {
    assert.ok(sitemap.includes(loc), `sitemap.xml missing ${loc}`);
  }

  const robots = readPublic('robots.txt');
  assert.match(robots, /Sitemap:\s*https:\/\/stereix-engine\.pages\.dev\/sitemap\.xml/);

  const headersFile = readPublic('_headers');
  assert.match(headersFile, /\/openapi\.json[\s\S]*Content-Type:\s*application\/openapi\+json;\s*charset=utf-8/);
  assert.match(headersFile, /\/\.well-known\/api-catalog[\s\S]*Content-Type:\s*application\/linkset\+json/);
  assert.match(headersFile, /\/llms\.txt[\s\S]*Content-Type:\s*text\/plain;\s*charset=utf-8/);
  assert.match(headersFile, /\/agents\.md[\s\S]*Content-Type:\s*text\/markdown;\s*charset=utf-8/);
  assert.match(headersFile, /Vary:\s*Accept/);
  assert.ok(Object.keys(MARKDOWN_PAGES).length === 7);
});
