/*
 * The setup page: one small file held in the firmware, with nothing from outside. Its words are
 * in one table (S), so Arabic can be added: give the table lang "ar" and dir "rtl"; the layout
 * uses start and end, not left and right.
 */
#include "setup_page.h"

#include <string.h>
#include <sys/socket.h>

#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "lwip/inet.h"

#include "portal.h"

static const char PAGE[] =
    "<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>Brick</title><style>"
    "*{box-sizing:border-box}body{margin:0 auto;padding:20px 16px;max-width:420px;background:#0c0c10;color:#fff;"
    "font:16px/1.4 system-ui,sans-serif}h1{font-size:26px;margin:0 0 4px}p{color:#b9b8b4;margin:0 0 14px}"
    "button,input{font:inherit;width:100%;border-radius:12px;border:1px solid #34353d;background:#1b1c22;color:#fff;"
    "padding:12px 14px;margin:0 0 8px}button{cursor:pointer;text-align:start}"
    ".net{display:flex;justify-content:space-between;align-items:center;gap:10px}.net span:first-child{overflow:hidden;"
    "text-overflow:ellipsis;white-space:pre}.net small{color:#9a9aa4;white-space:nowrap}"
    ".net[aria-pressed=true]{border-color:#7aebcc;background:#14302a}.net:disabled{opacity:.45}"
    "#go{background:#7aebcc;color:#06231b;font-weight:700;text-align:center;border:0;margin-top:8px}"
    "#go:disabled{opacity:.45}.row{display:flex;gap:8px}.row input{flex:1;min-width:0}.row button{width:auto;"
    "text-align:center}.quiet{background:none;border:0;color:#80cdff;text-align:center}"
    "#msg{margin:12px 0;padding:12px 14px;border-radius:12px;background:#1b1c22;color:#fff}[hidden]{display:none!important}"
    "</style></head><body>"
    "<h1 data-t=\"title\"></h1><p data-t=\"band\"></p>"
    "<div id=\"msg\" role=\"status\" hidden></div>"    /* above the list, so it is seen without scrolling */
    "<div id=\"form\"><div id=\"list\"></div><button type=\"button\" class=\"net\" id=\"other\" data-t=\"other\"></button>"
    "<input id=\"name\" hidden maxlength=\"32\" autocapitalize=\"none\" autocorrect=\"off\" spellcheck=\"false\">"
    "<div class=\"row\" id=\"pwrow\" hidden><input id=\"pw\" type=\"password\" maxlength=\"64\" autocapitalize=\"none\" "
    "autocorrect=\"off\" spellcheck=\"false\"><button type=\"button\" id=\"eye\"></button></div>"
    "<button type=\"button\" id=\"go\" data-t=\"connect\" disabled></button>"
    "<button type=\"button\" class=\"quiet\" id=\"again\" data-t=\"again\"></button></div>"
    "<p data-t=\"hotspot\"></p><script>"
    "const S={lang:'en',dir:'ltr',title:'Meet your Brick',"
    "band:'Your Brick uses 2.4 GHz Wi-Fi only, so 5 GHz-only networks are not listed.',"
    "hotspot:'Using an iPhone hotspot? Turn on Maximize Compatibility first.',"
    "other:'Other network',name:'Network name',pw:'Password',show:'Show',hide:'Hide',connect:'Connect',"
    "again:'Look again',looking:'Looking for networks\\u2026',open:'open',work:'needs a company sign-in',"
    "bars:['weak','fair','good','strong'],"
    "joining:'Joining\\u2026 Watch the round screen too.',"
    "done:'Nice to meet you. Your Brick is on Wi-Fi. You can close this page.',"
    "untimed:'Saved, but the time server did not answer, so there is no clock yet. If this network has a sign-in page, "
    "as in hotels, your Brick cannot use it: set it up again with another network or your phone\\u2019s hotspot.',"
    "password:'That password did not work. Check it and try again.',"
    "notfound:'I could not find that network. Only 2.4 GHz works. On an iPhone hotspot, turn on Maximize Compatibility.',"
    "nointernet:'Joined, but there is no internet. Sign-in pages, as in hotels, are not supported. Try another network "
    "or your phone\\u2019s hotspot.',"
    "other_fail:'I could not join that network. Please try again.',"
    "lost:'Your phone lost the Brick. Look at the round screen for what happened. To try again, scan its code.',"
    "closed:'Setup is closed. Tap Wi-Fi on your Brick to start again.'};"
    "const $=i=>document.getElementById(i);let pick=null,typed=false,timer=0,misses=0,nets='';"
    "document.documentElement.lang=S.lang;document.documentElement.dir=S.dir;"
    "document.querySelectorAll('[data-t]').forEach(e=>e.textContent=S[e.dataset.t]);"
    "$('name').placeholder=S.name;$('pw').placeholder=S.pw;$('eye').textContent=S.show;"
    "function say(t){$('msg').textContent=t;$('msg').hidden=!t;if(t)scrollTo(0,0)}"
    "function ready(){const n=typed?$('name').value:pick&&pick.name,p=$('pw').value.length;"
    "$('go').disabled=!n||(p>0&&p<8)||(!typed&&pick&&!pick.open&&p<8)}"
    "function choose(n,b){pick=n;typed=!n;document.querySelectorAll('.net').forEach(e=>e.setAttribute('aria-pressed',e===b));"
    "$('name').hidden=!typed;$('pwrow').hidden=!typed&&n.open;if(!typed&&n.open)$('pw').value='';ready();"
    "(typed?$('name'):n.open?$('go'):$('pw')).focus()}"
    "$('other').onclick=()=>choose(null,$('other'));$('name').oninput=$('pw').oninput=ready;"
    "$('eye').onclick=()=>{const h=$('pw').type==='password';$('pw').type=h?'text':'password';"
    "$('eye').textContent=h?S.hide:S.show};"
    "function row(n){const b=document.createElement('button'),a=document.createElement('span'),"
    "s=document.createElement('small');b.type='button';b.className='net';a.textContent=n.name;"
    "s.textContent=n.unusable?S.work:S.bars[n.bars-1]+(n.open?' \\u00b7 '+S.open:'');b.append(a,s);"
    "b.disabled=n.unusable;b.onclick=()=>choose(n,b);if(pick&&pick.name===n.name)b.setAttribute('aria-pressed',true);return b}"
    "async function look(tries){try{const r=await fetch('/networks'),j=await r.json();"
    "if(j.ready){const t=JSON.stringify(j.list);if(t!==nets){nets=t;$('list').replaceChildren(...j.list.map(row))}return}}"
    "catch(e){}$('list').textContent=S.looking;if(tries<15)setTimeout(look,1000,tries+1)}"
    "$('again').onclick=async()=>{nets='';$('list').textContent=S.looking;try{await fetch('/scan',{method:'POST',"
    "headers:{'Content-Type':'application/x-www-form-urlencoded'},body:''})}catch(e){}setTimeout(look,2500,0)};"
    "function busy(on){$('form').hidden=on}"
    "async function watch(){try{const j=await(await fetch('/status',{cache:'no-store'})).json();misses=0;"
    "if(j.stage==='done'){say(j.fail==='nointernet'?S.untimed:S.done);return}"
    "if(j.stage==='failed'){say(S[j.fail==='other'?'other_fail':j.fail]||S.other_fail);busy(false);return}"
    "if(j.stage==='off'){say(S.closed);return}"
    /* still waiting: the request never reached the Brick, so the form comes back */
    "if(j.stage==='waiting'||j.stage==='page'){say(S.other_fail);busy(false);return}}"
    "catch(e){if(++misses>8){say(S.lost);busy(false);return}}timer=setTimeout(watch,900)}"
    "$('go').onclick=async()=>{clearTimeout(timer);misses=0;const q=new URLSearchParams({"
    "ssid:typed?$('name').value:pick.name,pass:$('pw').value,"
    "tz:(Intl.DateTimeFormat().resolvedOptions().timeZone||''),off:String(-new Date().getTimezoneOffset())});"
    "busy(true);say(S.joining);try{const j=await(await fetch('/connect',{method:'POST',"
    "headers:{'Content-Type':'application/x-www-form-urlencoded'},body:q.toString()})).json();"
    "if(!j.ok){say(j.error);busy(false);return}}catch(e){}timer=setTimeout(watch,900)};"
    "look(0);</script></body></html>";

static httpd_handle_t s_server;
static setup_page_host_t s_host;

/* True only for a request that came in on the Brick's own network. */
static bool own_network(httpd_req_t *req)
{
    struct sockaddr_storage at;
    socklen_t len = sizeof at;
    if (getsockname(httpd_req_to_sockfd(req), (struct sockaddr *)&at, &len) != 0) return false;
    const uint32_t own = inet_addr(PORTAL_IP);
    if (at.ss_family == AF_INET) return ((struct sockaddr_in *)&at)->sin_addr.s_addr == own;
#if CONFIG_LWIP_IPV6
    if (at.ss_family == AF_INET6) {
        const struct sockaddr_in6 *six = (const struct sockaddr_in6 *)&at;
        return six->sin6_addr.un.u32_addr[2] == htonl(0x0000FFFF) && six->sin6_addr.un.u32_addr[3] == own;
    }
#endif
    return false;
}

/* The header's value, or false when it is not there or too long to be one of ours. */
static bool header(httpd_req_t *req, const char *name, char *value, size_t room)
{
    const size_t len = httpd_req_get_hdr_value_len(req, name);
    return len && len < room && httpd_req_get_hdr_value_str(req, name, value, room) == ESP_OK;
}

/* A header that must be exactly this, or (when optional) not there at all. */
static bool header_is(httpd_req_t *req, const char *name, const char *want, bool optional)
{
    if (!httpd_req_get_hdr_value_len(req, name)) return optional;
    char value[64];
    return header(req, name, value, sizeof value) && portal_header_exact(value, want);
}

static esp_err_t send_json(httpd_req_t *req, const char *json)
{
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, json);
}

static esp_err_t redirect(httpd_req_t *req)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", PORTAL_URL);
    return httpd_resp_sendstr(req, "Meet your Brick: " PORTAL_URL);
}

static esp_err_t networks(httpd_req_t *req)
{
    enum { ROOM = 4096 };
    char *out = heap_caps_malloc(ROOM, MALLOC_CAP_SPIRAM);
    if (!out) return httpd_resp_send_500(req);
    static const char head[] = "{\"ready\":true,\"list\":";
    memcpy(out, head, sizeof head);
    const size_t n = s_host.networks(out + sizeof head - 1, ROOM - sizeof head - 1);
    esp_err_t err;
    if (n) {
        strcat(out, "}");
        err = send_json(req, out);
    } else {
        err = send_json(req, "{\"ready\":false,\"list\":[]}");
    }
    free(out);
    return err;
}

static esp_err_t connect_to(httpd_req_t *req)
{
    char body[PORTAL_BODY_MAX + 1];
    char type[64];
    if (!req->content_len || req->content_len > PORTAL_BODY_MAX
        || !header(req, "Content-Type", type, sizeof type) || !portal_form_type(type))
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Bad request");
    size_t got = 0;
    while (got < req->content_len) {
        const int n = httpd_req_recv(req, body + got, req->content_len - got);
        if (n <= 0) return ESP_FAIL;        /* the server closes the connection */
        got += (size_t)n;
    }
    wifi_creds_t creds;
    const char *why = portal_form(body, got, &creds);
    memset(body, 0, sizeof body);
    if (!why && !s_host.submit(&creds)) why = "One moment: still busy with the last try.";
    memset(&creds, 0, sizeof creds);
    if (!why) return send_json(req, "{\"ok\":true}");
    char json[128] = "{\"ok\":false,\"error\":\"";        /* why is one of portal.c's plain sentences */
    strlcat(json, why, sizeof json);
    strlcat(json, "\"}", sizeof json);
    return send_json(req, json);
}

static esp_err_t answer(httpd_req_t *req)
{
    if (!own_network(req)) return ESP_FAIL;     /* close without a word */
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const bool post = req->method == HTTP_POST;
    const route_t route = portal_route(req->uri, post);
    /* what changes anything must come from the page itself */
    if (post && (!header_is(req, "Host", PORTAL_IP, false) || !header_is(req, "Origin", "http://" PORTAL_IP, true)))
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Not from here");
    s_host.requested(route == ROUTE_PAGE);
    switch (route) {
    case ROUTE_PAGE:
        httpd_resp_set_type(req, "text/html; charset=utf-8");
        return httpd_resp_send(req, PAGE, sizeof PAGE - 1);
    case ROUTE_NETWORKS: return networks(req);
    case ROUTE_STATUS: {
        int stage = 0, fail = 0;
        s_host.status(&stage, &fail);
        char json[64] = "{\"stage\":\"";
        strlcat(json, setup_stage_name(stage), sizeof json);
        strlcat(json, "\",\"fail\":\"", sizeof json);
        strlcat(json, setup_fail_name(fail), sizeof json);
        strlcat(json, "\"}", sizeof json);
        return send_json(req, json);
    }
    case ROUTE_CONNECT: return connect_to(req);
    case ROUTE_SCAN:
        s_host.scan();
        return send_json(req, "{\"ok\":true}");
    default: return redirect(req);
    }
}

bool setup_page_start(const setup_page_host_t *host)
{
    if (s_server) return true;
    s_host = *host;
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();    /* one task: one request at a time */
    cfg.core_id = 0;
    cfg.stack_size = 6144;
    cfg.max_open_sockets = 4;
    cfg.lru_purge_enable = true;                    /* phones open several and leave them */
    cfg.recv_wait_timeout = 3;
    cfg.send_wait_timeout = 3;
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    if (httpd_start(&s_server, &cfg) != ESP_OK) return false;
    const httpd_uri_t get = { .uri = "/*", .method = HTTP_GET, .handler = answer };
    const httpd_uri_t post = { .uri = "/*", .method = HTTP_POST, .handler = answer };
    if (httpd_register_uri_handler(s_server, &get) != ESP_OK || httpd_register_uri_handler(s_server, &post) != ESP_OK) {
        setup_page_stop();
        return false;
    }
    return true;
}

void setup_page_stop(void)
{
    if (!s_server) return;
    httpd_stop(s_server);
    s_server = NULL;
}
