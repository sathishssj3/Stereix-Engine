// Cloudflare Pages Middleware: Redirect legacy nexvr-engine.pages.dev to stereix-engine.pages.dev
export async function onRequest(context) {
  const url = new URL(context.request.url);
  
  if (url.hostname === 'nexvr-engine.pages.dev') {
    url.hostname = 'stereix-engine.pages.dev';
    return Response.redirect(url.toString(), 301);
  }
  
  return context.next();
}
