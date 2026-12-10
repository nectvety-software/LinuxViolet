/* JavaScript support for nova-browser: QuickJS-ng + a small HTML DOM.
 *
 * The page HTML is parsed into a DOM, inline scripts run against it, and
 * the resulting DOM is serialized back to HTML for the line renderer.
 * Only a browser subset is provided: no network (fetch/XHR), no canvas,
 * no localStorage; timers, events, alerts and location work.
 */
#ifndef NOVA_BROWSER_JS_H
#define NOVA_BROWSER_JS_H

/* Build the DOM from page HTML and run its inline scripts.
 * url is the page address (used by location.href and relative links).
 * Returns 1 when the engine ran, 0 when JS is unavailable (fallback). */
int js_page_load(const char *html, int len, const char *url);

/* Serialize the live DOM into out. Returns bytes written (0 on error). */
int js_page_serialize(char *out, int cap);

/* Destroy the page DOM, timers and JS context. */
void js_page_close(void);

/* Main-loop pump: run due timers and fire load events.
 * Returns 0 = idle, 1 = DOM changed (re-render), 2 = host UI needs redraw. */
int js_tick(void);

/* Tap on the idx-th link of the current document. Dispatches a bubbling
 * click event on the matching <a>. Returns 1 when default was prevented
 * (caller must not navigate), 0 when the caller should open url. */
int js_click_link(int idx, const char *url);

/* Navigation requested from script (location, el.click()): returns URL
 * pointer or NULL. Caller resolves it against cur_url and loads the page. */
const char *js_take_nav(void);

/* Host callbacks implemented by main.c. */
extern void js_host_alert(const char *msg);
extern void js_host_log(const char *msg);

#endif
