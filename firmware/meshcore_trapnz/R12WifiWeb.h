// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#ifdef ESP_PLATFORM
#include <esp_system.h>
#endif
// Included only in the Heltec maintenance server after Gateway.h.  The HTTP
// connection is local to the protected hotspot.  Keep old credentials private.
bool siteWifiSubmit(const char *s,size_t sn,const char *p,size_t pn);
namespace wifi12web {
static char nonce[33];
inline void send(AsyncWebServerRequest *req,int code,const char *body) {
  auto *reply=req->beginResponse(code,"text/html; charset=utf-8",body);
  reply->addHeader("Cache-Control","no-store");
  reply->addHeader("Content-Security-Policy","default-src 'none'; frame-ancestors 'none'; form-action 'self'; base-uri 'none'");
  reply->addHeader("Referrer-Policy","no-referrer");
  reply->addHeader("X-Content-Type-Options","nosniff");
  req->send(reply);
}
inline bool authorise(AsyncWebServerRequest *req) {
  const char *pass=siteUploadPassword();
  const String host=WiFi.softAPIP().toString();
  if (!pass || !*pass || WiFi.getMode()!=WIFI_AP || !host.length() ||
      req->host()!=host || req->url()!="/wifi" ||
      (req->hasHeader("Origin") && req->header("Origin")!=String("http://")+host)) {
    send(req,403,"Use the local maintenance hotspot.");
    return false;
  }
  if (!req->authenticate("update",pass)) {
    req->requestAuthentication();
    return false;
  }
  return true;
}
inline void form(AsyncWebServerRequest *req) {
  if (!authorise(req)) return;
  if (req->params()) return send(req,400,"Use /wifi without parameters.");
  char page[1100];
  int n=snprintf(page,sizeof page,
      "<!doctype html><html lang=en><meta name=viewport content='width=device-width, initial-scale=1'>"
      "<title>Gateway Wi-Fi</title><h1>Change gateway Wi-Fi</h1>"
      "<p>Use a trusted device on the protected hotspot.  Enter the new site network.  "
      "The gateway will restart and disconnect this page.  It saves the network only "
      "after verifying the current receiver.  Keep power on.</p>"
      "<form method=post action=/wifi autocomplete=off>"
      "<input type=hidden name=t value='%s'>"
      "<p><label>Network name (1 to 32 bytes)<br><input name=s required maxlength=32 autocapitalize=off spellcheck=false></label>"
      "<p><label>Network password (8 to 63 bytes)<br><input type=password name=p required minlength=8 maxlength=63 autocomplete=new-password></label>"
      "<p><button>Restart, test and save if verified</button></form>"
      "<p>Check <code>rx wifi</code> in Repeater Admin after restart.</html>",nonce);
  if (n<=0 || size_t(n)>=sizeof page) return send(req,500,"Form unavailable.");
  send(req,200,page);
}
inline void submit(AsyncWebServerRequest *req) {
  if (!authorise(req)) return;
  if (req->contentType()!="application/x-www-form-urlencoded" ||
      !req->contentLength() || req->contentLength()>384 || req->params()!=3)
    return send(req,400,"Use the Wi-Fi form.");
  auto *t=req->getParam("t",true);
  auto *s=req->getParam("s",true);
  auto *p=req->getParam("p",true);
  if (!t || !s || !p || t->value().length()!=32 || t->value()!=nonce)
    return send(req,403,"Reopen the Wi-Fi form.");
  if (!siteWifiSubmit(s->value().c_str(),s->value().length(),p->value().c_str(),p->value().length()))
    return send(req,409,"Change declined.  Check field lengths, empty queue and maintenance mode.");
  send(req,202,"<h1>Test queued</h1>Keep power on.  After restart use <code>rx wifi</code> in Repeater Admin.  Look for <code>verified</code> and result 200.");
}
inline void mount(AsyncWebServer *server) {
  // Fresh per AP window. Interlock in SiteGateway prevents reusing the form.
  uint8_t bytes[16];
  esp_fill_random(bytes,sizeof bytes);
  for (unsigned i=0;i<sizeof bytes;++i) snprintf(nonce+2*i,3,"%02x",unsigned(bytes[i]));
  server->on("/wifi",HTTP_GET,form);
  server->on("/wifi",HTTP_POST,submit);
}
} // namespace wifi12web
