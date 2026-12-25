// control.mm — PC live panel: tiny HTTP server on LAN (port 18765).
// Browser on PC (same WiFi) -> http://<phone-ip>:18765/
//   GET  /          panel page (polls /status every 2s)
//   GET  /status    {"ent":N,"game_ready":0/1,"bridge":"brg=.. rdy=.. ent=.."}
//   GET  /config    current config JSON
//   POST /set?k=esp_box&v=1   toggle a feature by config key
// No auth by design (LAN party tool) — keep it on trusted WiFi only.
#import <Foundation/Foundation.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <unistd.h>
#include <pthread.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "ps_runtime.h"
#include "ts_api.h"
#include "il2cpp_bridge.h"

using namespace ps;

static const int kCtlPort = 18765;

static void send_all(int fd, const char* buf, int len) {
    int sent = 0;
    while (sent < len) {
        int n = (int)send(fd, buf + sent, (size_t)(len - sent), 0);
        if (n <= 0) break;
        sent += n;
    }
}

static void send_http(int fd, const char* ctype, const char* body, int blen) {
    char hdr[256];
    int hl = snprintf(hdr, sizeof(hdr),
                      "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
                      ctype, blen);
    send_all(fd, hdr, hl);
    send_all(fd, body, blen);
}

static const char* kPage =
    "<!doctype html><title>Tsunde PC Panel</title>"
    "<style>body{font-family:monospace;background:#0b1220;color:#dbeafe;padding:20px}"
    "button{margin:2px;padding:6px 10px} .on{background:#2f9e63;color:#fff} .off{background:#334155;color:#cbd5e1}</style>"
    "<h2>Tsunde PC Panel</h2><div id=st>loading…</div><div id=btns></div>"
    "<script>"
    "async function refresh(){"
    "let s=await(await fetch('/status')).json();"
    "let c=await(await fetch('/config')).json();"
    "document.getElementById('st').innerText='ent='+s.ent+' ready='+s.game_ready+' '+s.bridge;"
    "let h='';for(let k in c){if(typeof c[k]==='boolean'){h+='<button class='+(c[k]?'on':'off')+' onclick=\"setF(\\''+k+'\\','+(c[k]?'0':'1')+')\">'+k+'='+(c[k]?'ON':'OFF')+'</button> '}}"
    "document.getElementById('btns').innerHTML=h;}"
    "async function setF(k,v){await fetch('/set?k='+k+'&v='+v,{method:'POST'});refresh();}"
    "refresh();setInterval(refresh,2000);"
    "</script>";

static int find_fid(const char* key) {
    const FeatureDef* d = feature_defs();
    for (int i = 0; i < F_COUNT; ++i) if (strcmp(d[i].key, key) == 0) return d[i].id;
    return -1;
}

static void handle_client(int fd) {
    char req[4096];
    int n = (int)recv(fd, req, sizeof(req) - 1, 0);
    if (n <= 0) { close(fd); return; }
    req[n] = 0;

    if (strstr(req, "GET /status") == req || strstr(req, "GET /status") != NULL) {
        Runtime* rt = runtime();
        char brg[192];
        brg[0] = 0;
        ts_il2cpp_status(brg, (int)sizeof(brg));
        char body[512];
        int bl = snprintf(body, sizeof(body),
                          "{\"ent\":%d,\"game_ready\":%d,\"bridge\":\"%s\"}",
                          rt->eng.ent_count, rt->eng.game_ready ? 1 : 0, brg);
        send_http(fd, "application/json", body, bl);
    } else if (strstr(req, "GET /harvest") != NULL) {
        // Tail of Documents/tsunde_harvest.log (last ~6000 bytes).
        NSArray* dirs = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
        NSString* path = (dirs.count > 0)
            ? [dirs[0] stringByAppendingPathComponent:@"tsunde_harvest.log"] : @"/tmp/tsunde_harvest.log";
        FILE* fp = fopen([path UTF8String], "rb");
        static char tail[8192];
        int tl = 0;
        if (fp) {
            fseek(fp, 0, SEEK_END);
            long sz = ftell(fp);
            long want = sz > 6000 ? sz - 6000 : 0;
            fseek(fp, want, SEEK_SET);
            tl = (int)fread(tail, 1, sizeof(tail) - 1, fp);
            fclose(fp);
        }
        tail[tl] = 0;
        char body[16384];
        int bl = snprintf(body, sizeof(body), "%s", tail);
        send_http(fd, "text/plain", body, bl);
    } else if (strstr(req, "GET /config") != NULL) {
        char body[2048];
        int bl = config_save(&runtime()->cfg, body, (int)sizeof(body));
        if (bl < 0) bl = 0;
        send_http(fd, "application/json", body, bl);
    } else if (strstr(req, "/set?") != NULL) {
        const char* k = strstr(req, "k=");
        const char* v = strstr(req, "v=");
        if (k && v) {
            char key[64];
            int ki = 0;
            for (const char* p = k + 2; *p && *p != '&' && *p != ' ' && ki < 63; ++p) key[ki++] = *p;
            key[ki] = 0;
            int fid = find_fid(key);
            if (fid >= 0) ts_core_feature_set(fid, v[2] == '1' ? 1 : 0);
        }
        send_http(fd, "application/json", "{\"ok\":1}", 8);
    } else {
        send_http(fd, "text/html", kPage, (int)strlen(kPage));
    }
    close(fd);
}

static void* ctl_thread(void* arg) {
    (void)arg;
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) return NULL;
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons((unsigned short)kCtlPort);
    if (bind(srv, (struct sockaddr*)&addr, sizeof(addr)) != 0) { close(srv); return NULL; }
    if (listen(srv, 8) != 0) { close(srv); return NULL; }
    for (;;) {
        int fd = accept(srv, NULL, NULL);
        if (fd < 0) continue;
        handle_client(fd);
    }
    return NULL;
}

extern "C" void ts_control_start(void) {
    static int started = 0;
    if (started) return;
    started = 1;
    pthread_t th;
    if (pthread_create(&th, NULL, ctl_thread, NULL) == 0) pthread_detach(th);
}
