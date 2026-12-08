import {
  MARKDOWN_PAGES,
  appendVary,
  buildNotFoundMarkdown,
  copySecurityHeaders,
  normalizePageRoute,
  prefersMarkdown,
} from './_lib/agent-markdown.js';
import { apiError } from './_lib/api-response.js';

// Cloudflare Pages Middleware:
// 1. Redirect legacy nexvr-engine.pages.dev to stereix-engine.pages.dev
// 2. Return structured JSON errors on /api/* fallthrough 4xx/5xx responses
// 3. Negotiate text/markdown for agents on HTML routes and 404 responses
export async function onRequest(context) {
  const url = new URL(context.request.url);

  if (url.hostname === 'nexvr-engine.pages.dev') {
    url.hostname = 'stereix-engine.pages.dev';
    return Response.redirect(url.toString(), 301);
  }

  const isApiRoute = url.pathname === '/api' || url.pathname.startsWith('/api/');
  if (isApiRoute) {
    const response = await context.next();
    const contentType = (response.headers.get('content-type') || '').toLowerCase();
    if (response.status >= 400 && !contentType.includes('application/json')) {
      return apiError({
        status: response.status,
        code: response.status === 404 ? 'ENDPOINT_NOT_FOUND' : 'API_ERROR',
        message:
          response.status === 404
            ? `No API endpoint is mapped at ${url.pathname}.`
            : `API request failed with HTTP ${response.status}.`,
        hint: 'Inspect available routes at GET /api, /openapi.json, or https://stereix-engine.pages.dev/docs.',
        method: context.request.method,
      });
    }
    return response;
  }

  const method = context.request.method;
  if (method !== 'GET' && method !== 'HEAD') {
    return context.next();
  }

  const response = await context.next();
  const wantsMarkdown = prefersMarkdown(context.request.headers.get('accept'));
  const isHead = method === 'HEAD';

  if (response.status === 404) {
    if (wantsMarkdown) {
      const headers = new Headers();
      copySecurityHeaders(response.headers, headers);
      headers.set('Content-Type', 'text/markdown; charset=utf-8');
      headers.set('Cache-Control', 'no-store');
      appendVary(headers, 'Accept');
      return new Response(isHead ? null : buildNotFoundMarkdown(url.pathname), {
        status: 404,
        headers,
      });
    }

    const headers = new Headers(response.headers);
    appendVary(headers, 'Accept');
    return new Response(response.body, {
      status: response.status,
      statusText: response.statusText,
      headers,
    });
  }

  if (response.status === 200) {
    const route = normalizePageRoute(url.pathname);
    if (route && MARKDOWN_PAGES[route]) {
      if (wantsMarkdown) {
        const headers = new Headers();
        copySecurityHeaders(response.headers, headers);
        headers.set('Content-Type', 'text/markdown; charset=utf-8');
        headers.set('Cache-Control', 'public, max-age=0, must-revalidate');
        appendVary(headers, 'Accept');
        return new Response(isHead ? null : MARKDOWN_PAGES[route], {
          status: 200,
          headers,
        });
      }

      const headers = new Headers(response.headers);
      appendVary(headers, 'Accept');
      return new Response(response.body, {
        status: response.status,
        statusText: response.statusText,
        headers,
      });
    }
  }

  return response;
}
