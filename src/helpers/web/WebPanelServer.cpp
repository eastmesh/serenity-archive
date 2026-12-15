#include "WebPanelServer.h"

#if defined(ESP_PLATFORM) && WITH_WEB_PANEL

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_idf_version.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lwip/sockets.h>
#include <string.h>
#include <strings.h>
#include <Update.h>

#include "CaptivePortal.h"
#include "EastMeshFavicon.h"

// The Farscape companion's pages, served over plain HTTP on port 80. Without TLS there is
// no ~40 KB session to fit in internal RAM, which leaves that RAM for message history.
// The pages are stored gzipped (see tools/build-companion-panel.py).
#include "CompanionPanelHtml.h"
#include "EinkPage.h"

namespace {

#ifndef WEB_PANEL_STACK_SIZE
  #define WEB_PANEL_STACK_SIZE 6144
#endif

#ifndef WEB_PANEL_IDLE_TIMEOUT_MS
  #define WEB_PANEL_IDLE_TIMEOUT_MS (15UL * 60UL * 1000UL)
#endif

constexpr size_t kWebServerStackSize = WEB_PANEL_STACK_SIZE;
constexpr size_t kWebPasswordBufferSize = 80;
constexpr size_t kWebCommandBufferSize = 192;
constexpr size_t kWebReplyBufferSize = 256;
constexpr size_t kWebQueryBufferSize = 160;
constexpr size_t kWebPageChunkSize = 768;
constexpr size_t kWebFirmwareChunkSize = 4096;
constexpr unsigned long kWebIdleTimeoutMs = WEB_PANEL_IDLE_TIMEOUT_MS;
#ifndef FARSCAPE_EINK_REPLY_SIZE
  #define FARSCAPE_EINK_REPLY_SIZE 10240
#endif
constexpr size_t kEinkReplySize = FARSCAPE_EINK_REPLY_SIZE;
constexpr size_t kEinkBodySize = 1024;     // a reply form: 160 bytes of text, URL-encoded, and the other fields
constexpr size_t kEinkSignInSize = 1536;
constexpr const char* kSessionCookie = "farscape";

  #define WEB_PANEL_LOG(...) do { } while (0)

char* allocScratchBuffer(size_t size) {
  void* ptr = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (ptr == nullptr) {
    ptr = heap_caps_malloc(size, MALLOC_CAP_8BIT);
  }
  return static_cast<char*>(ptr);
}

void freeScratchBuffer(void* ptr) {
  if (ptr != nullptr) {
    heap_caps_free(ptr);
  }
}

// Internal heap headroom needed before starting the listener. Plain HTTP needs only
// socket buffers and the per-request buffers (which prefer PSRAM where there is some).
constexpr size_t kWebMinFreeHeap = 20U * 1024U;
constexpr size_t kWebMinLargestHeap = 10U * 1024U;
// Below this largest-block size requests start failing; tear the listener down and
// re-create it so its buffers are returned and coalesced.
constexpr size_t kWebHealLargestHeap = 6U * 1024U;

// Mark a one-shot response so the socket is released as soon as it is sent.
// Page loads open several parallel connections; with a small socket pool and LRU
// purge each one otherwise evicts a live connection. The authenticated polling
// connection keeps keep-alive.
void markCloseAfterSend(httpd_req_t* req) {
  httpd_resp_set_hdr(req, "Connection", "close");
}

esp_err_t finishAndClose(httpd_req_t* req, esp_err_t rc) {
  int fd = httpd_req_to_sockfd(req);
  if (fd >= 0) {
    httpd_sess_trigger_close(req->handle, fd);
  }
  return rc;
}

void rebootAfterFirmwareUpdateTask(void*) {
  vTaskDelay(pdMS_TO_TICKS(1200));
  esp_restart();
}

void bytesToHexUpper(const uint8_t* src, size_t len, char* dst, size_t dst_size) {
  if (dst_size == 0) {
    return;
  }
  size_t di = 0;
  for (size_t i = 0; i < len && di + 2 < dst_size; ++i) {
    snprintf(&dst[di], dst_size - di, "%02X", src[i]);
    di += 2;
  }
  dst[(di < dst_size) ? di : (dst_size - 1)] = 0;
}

esp_err_t sendChunk(httpd_req_t* req, const char* text) {
  return httpd_resp_sendstr_chunk(req, text != nullptr ? text : "");
}

// Sends a page stored gzipped. Every browser the page supports accepts gzip.
esp_err_t sendGzipPage(httpd_req_t* req, const uint8_t* data, size_t len) {
  httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
  const char* text = reinterpret_cast<const char*>(data);
  size_t offset = 0;
  while (offset < len) {
    const size_t chunk_len = ((len - offset) > kWebPageChunkSize) ? kWebPageChunkSize : (len - offset);
    if (httpd_resp_send_chunk(req, &text[offset], chunk_len) != ESP_OK) {
      httpd_resp_send_chunk(req, nullptr, 0);
      return ESP_FAIL;
    }
    offset += chunk_len;
  }
  return httpd_resp_send_chunk(req, nullptr, 0);
}


// ---------- captive portal (the open setup network)

// What a phone's connectivity check expects once it has pressed Done on the landing page,
// so it treats the network as signed in and stays on it without asking again.
struct ProbeAnswer {
  const char* path;
  const char* status;
  const char* type;
  const char* body;
};
constexpr const char* kAppleSuccess = "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>";
constexpr ProbeAnswer kProbeAnswers[] = {
  {"/hotspot-detect.html", "200 OK", "text/html", kAppleSuccess},  // iPhone, iPad, Mac
  {"/library/test/success.html", "200 OK", "text/html", kAppleSuccess},
  {"/generate_204", "204 No Content", nullptr, ""},  // Android, ChromeOS
  {"/gen_204", "204 No Content", nullptr, ""},
  {"/connecttest.txt", "200 OK", "text/plain", "Microsoft Connect Test"},  // Windows
  {"/ncsi.txt", "200 OK", "text/plain", "Microsoft NCSI"},
  {"/success.txt", "200 OK", "text/plain", "success\n"},  // Firefox
  {"/canonical.html", "200 OK", "text/html",
   "<meta http-equiv=\"refresh\" content=\"0;url=https://support.mozilla.org/kb/captive-portal\"/>"},
};

// True when the request's path (before any query) is `path`.
bool uriPathIs(const char* uri, const char* path) {
  const size_t n = strlen(path);
  return strncmp(uri, path, n) == 0 && (uri[n] == 0 || uri[n] == '?');
}

bool endsWith(const char* text, const char* tail) {
  const size_t a = strlen(text), b = strlen(tail);
  return a >= b && strcasecmp(text + a - b, tail) == 0;
}

// The IPv4 address at one end of a socket, in network byte order, or 0. The server's
// sockets are IPv6 ones, so IPv4 peers show up as IPv4-mapped addresses.
uint32_t socketIpv4(int fd, bool peer) {
  struct sockaddr_storage addr;
  socklen_t len = sizeof(addr);
  memset(&addr, 0, sizeof(addr));
  const int rc = peer ? getpeername(fd, reinterpret_cast<struct sockaddr*>(&addr), &len)
                      : getsockname(fd, reinterpret_cast<struct sockaddr*>(&addr), &len);
  if (rc != 0) {
    return 0;
  }
  if (addr.ss_family == AF_INET) {
    return reinterpret_cast<struct sockaddr_in*>(&addr)->sin_addr.s_addr;
  }
#if LWIP_IPV6
  if (addr.ss_family == AF_INET6) {
    const uint8_t* b = reinterpret_cast<struct sockaddr_in6*>(&addr)->sin6_addr.s6_addr;
    static const uint8_t kMapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
    if (memcmp(b, kMapped, sizeof(kMapped)) == 0) {
      uint32_t ip;
      memcpy(&ip, b + 12, 4);
      return ip;
    }
  }
#endif
  return 0;
}

void formatIpv4(uint32_t ip, char* out, size_t out_size) {
  const uint8_t* b = reinterpret_cast<const uint8_t*>(&ip);
  snprintf(out, out_size, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
}

esp_err_t sendRedirect(httpd_req_t* req, const char* status, const char* location) {
  httpd_resp_set_status(req, status);
  httpd_resp_set_hdr(req, "Location", location);
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  markCloseAfterSend(req);
  return finishAndClose(req, httpd_resp_send(req, nullptr, 0));
}

void noGlobalContextFree(void*) {
}

}  // namespace

WebPanelServer::WebPanelServer()
    : _runner(nullptr), _portal(nullptr), _server(nullptr), _token{0}, _last_activity_ms(0),
      _start_deferred_count(0), _restart_count(0), _route_context{this} {
}

void WebPanelServer::setCommandRunner(WebPanelCommandRunner* runner) {
  _runner = runner;
}

bool WebPanelServer::start() {
  if (_server != nullptr || _runner == nullptr) {
    return _server != nullptr;
  }

  const size_t free_heap = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  const size_t largest_heap = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (free_heap < kWebMinFreeHeap || largest_heap < kWebMinLargestHeap) {
    _start_deferred_count++;
    WEB_PANEL_LOG("server start deferred: heap_free=%u heap_max=%u need=%u/%u", static_cast<unsigned>(free_heap),
                  static_cast<unsigned>(largest_heap), static_cast<unsigned>(kWebMinFreeHeap),
                  static_cast<unsigned>(kWebMinLargestHeap));
    return false;
  }

  noteActivity();

  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  httpd_config_t& http = config;
  http.server_port = 80;
  // Plain sockets are cheap, so a few browsers can stay connected at once.
  http.max_open_sockets = 4;
  http.max_uri_handlers = 16;
  http.max_resp_headers = 6;
  http.backlog_conn = 2;
  http.recv_wait_timeout = 15;
  http.send_wait_timeout = 15;
  // Evict the least-recently-used connection when the pool is full. Without this,
  // clients that vanish without closing (lid shut, out of range) permanently occupy
  // the sockets and every later connect is reset (Firefox PR_CONNECT_RESET_ERROR).
  http.lru_purge_enable = true;
  http.stack_size = kWebServerStackSize;
  // For the not-found handler, which gets no route context. Owned elsewhere, so not freed on stop.
  http.global_user_ctx = this;
  http.global_user_ctx_free_fn = &noGlobalContextFree;
  esp_err_t rc = httpd_start(&_server, &config);
  if (rc != ESP_OK) {
    _server = nullptr;
    WEB_PANEL_LOG("server start failed rc=0x%x", static_cast<unsigned>(rc));
    return false;
  }

  httpd_uri_t index_uri = {.uri = "/", .method = HTTP_GET, .handler = &WebPanelServer::handleIndex, .user_ctx = &_route_context};
  httpd_uri_t favicon_uri = {.uri = "/favicon.ico", .method = HTTP_GET, .handler = &WebPanelServer::handleFavicon, .user_ctx = &_route_context};
  httpd_uri_t app_uri = {.uri = "/app", .method = HTTP_GET, .handler = &WebPanelServer::handleApp, .user_ctx = &_route_context};
  httpd_uri_t login_uri = {.uri = "/login", .method = HTTP_POST, .handler = &WebPanelServer::handleLogin, .user_ctx = &_route_context};
  httpd_uri_t command_uri = {.uri = "/api/command", .method = HTTP_POST, .handler = &WebPanelServer::handleCommand, .user_ctx = &_route_context};
  httpd_uri_t firmware_update_uri = {.uri = "/api/firmware-update", .method = HTTP_POST, .handler = &WebPanelServer::handleFirmwareUpdate, .user_ctx = &_route_context};
  httpd_register_uri_handler(_server, &index_uri);
  httpd_register_uri_handler(_server, &favicon_uri);
  httpd_register_uri_handler(_server, &app_uri);
  httpd_register_uri_handler(_server, &login_uri);
  httpd_register_uri_handler(_server, &command_uri);
  httpd_register_uri_handler(_server, &firmware_update_uri);
  httpd_uri_t farscape_get_uri = {.uri = "/api/farscape", .method = HTTP_GET, .handler = &WebPanelServer::handleFarscapeApi, .user_ctx = &_route_context};
  httpd_uri_t farscape_post_uri = {.uri = "/api/farscape", .method = HTTP_POST, .handler = &WebPanelServer::handleFarscapeApi, .user_ctx = &_route_context};
  httpd_register_uri_handler(_server, &farscape_get_uri);
  httpd_register_uri_handler(_server, &farscape_post_uri);
  // The e-reader page, for browsers without JavaScript: signs in with a cookie instead of a header.
  httpd_uri_t eink_uri = {.uri = "/eink", .method = HTTP_GET, .handler = &WebPanelServer::handleEink, .user_ctx = &_route_context};
  httpd_uri_t eink_post_uri = {.uri = "/eink", .method = HTTP_POST, .handler = &WebPanelServer::handleEinkPost, .user_ctx = &_route_context};
  httpd_uri_t eink_stamp_uri = {.uri = "/eink/stamp", .method = HTTP_GET, .handler = &WebPanelServer::handleEinkStamp, .user_ctx = &_route_context};
  httpd_uri_t eink_css_uri = {.uri = "/eink.css", .method = HTTP_GET, .handler = &WebPanelServer::handleEinkCss, .user_ctx = &_route_context};
  httpd_register_uri_handler(_server, &eink_uri);
  httpd_register_uri_handler(_server, &eink_post_uri);
  httpd_register_uri_handler(_server, &eink_stamp_uri);
  httpd_register_uri_handler(_server, &eink_css_uri);
  // The captive portal's landing page, and everything else (a phone's connectivity check).
  httpd_uri_t portal_uri = {.uri = "/portal", .method = HTTP_GET, .handler = &WebPanelServer::handlePortal, .user_ctx = &_route_context};
  httpd_uri_t portal_done_uri = {.uri = "/portal", .method = HTTP_POST, .handler = &WebPanelServer::handlePortalDone, .user_ctx = &_route_context};
  httpd_register_uri_handler(_server, &portal_uri);
  httpd_register_uri_handler(_server, &portal_done_uri);
#if defined(FARSCAPE_MQTT_BRIDGE)
  httpd_uri_t mqtt_uri = {.uri = "/mqtt", .method = HTTP_GET, .handler = &WebPanelServer::handleMqtt, .user_ctx = &_route_context};
  httpd_register_uri_handler(_server, &mqtt_uri);
#endif
  httpd_register_err_handler(_server, HTTPD_404_NOT_FOUND, &WebPanelServer::handleNotFound);


  WEB_PANEL_LOG("server started t=%lu on http://%s/", static_cast<unsigned long>(millis()), WiFi.localIP().toString().c_str());
  return true;
}

void WebPanelServer::stop(bool clear_session) {
  if (_server != nullptr) {
    httpd_handle_t server = _server;
    _server = nullptr;
    WEB_PANEL_LOG("server stopped");
    httpd_stop(server);
  }
  if (clear_session) {
    _token[0] = 0;
    _last_activity_ms = 0;
  }
}

bool WebPanelServer::isRunning() const {
  return _server != nullptr;
}

bool WebPanelServer::hasSessionToken() const {
  return _token[0] != 0;
}

bool WebPanelServer::isIdle(unsigned long now_ms, unsigned long quiet_ms) const {
  const unsigned long last = _last_activity_ms;  // read once; the httpd task may update it
  if (last == 0) {
    return true;
  }
  if ((long)(now_ms - last) < 0) {  // activity landed after now_ms was sampled
    return false;
  }
  return now_ms - last >= quiet_ms;
}

bool WebPanelServer::isHeapStarved() {
  return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < kWebHealLargestHeap;
}

void WebPanelServer::noteRestart() {
  _restart_count++;
}

bool WebPanelServer::shouldAutoLock(unsigned long now_ms) const {
  const unsigned long last = _last_activity_ms;  // read once; the httpd task may update it
  if (_server == nullptr || _token[0] == 0 || kWebIdleTimeoutMs == 0 || last == 0) {
    return false;
  }
  if ((long)(now_ms - last) < 0) {  // activity landed after now_ms was sampled
    return false;
  }
  return now_ms - last >= kWebIdleTimeoutMs;
}

void WebPanelServer::lockSession() {
  _token[0] = 0;
  _last_activity_ms = 0;
}

esp_err_t WebPanelServer::handleIndex(httpd_req_t* req) {
  auto* ctx = static_cast<RouteContext*>(req->user_ctx);
  if (ctx == nullptr || ctx->self == nullptr) {
    return httpd_resp_send_500(req);
  }
  esp_err_t portal_rc = ESP_OK;
  if (ctx->self->answerPortalRequest(req, &portal_rc)) {
    return portal_rc;
  }
  ctx->self->noteActivity();
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  markCloseAfterSend(req);
  return finishAndClose(req, sendGzipPage(req, kCompanionPanelLoginGz, kCompanionPanelLoginGzLen));
}

esp_err_t WebPanelServer::handlePortal(httpd_req_t* req) {
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  markCloseAfterSend(req);
  return finishAndClose(req, sendGzipPage(req, kCompanionPanelPortalGz, kCompanionPanelPortalGzLen));
}

// Done on the landing page: from now on this phone's connectivity check is told it's online.
esp_err_t WebPanelServer::handlePortalDone(httpd_req_t* req) {
  auto* ctx = static_cast<RouteContext*>(req->user_ctx);
  if (ctx != nullptr && ctx->self != nullptr && ctx->self->isPortalRequest(req)) {
    ctx->self->_portal->markDone(socketIpv4(httpd_req_to_sockfd(req), true));
  }
  return sendRedirect(req, "303 See Other", "/portal?done=1");
}

// The hidden MQTT bridge page: not found unless it has been turned on in Settings.
esp_err_t WebPanelServer::handleMqtt(httpd_req_t* req) {
#if defined(FARSCAPE_MQTT_BRIDGE)
  auto* ctx = static_cast<RouteContext*>(req->user_ctx);
  if (ctx != nullptr && ctx->self != nullptr && ctx->self->_runner != nullptr && ctx->self->_runner->isMqttPageOn()) {
    ctx->self->noteActivity();
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    markCloseAfterSend(req);
    return finishAndClose(req, sendGzipPage(req, kCompanionPanelMqttGz, kCompanionPanelMqttGzLen));
  }
#endif
  return handleNotFound(req, HTTPD_404_NOT_FOUND);
}

esp_err_t WebPanelServer::handleNotFound(httpd_req_t* req, httpd_err_code_t error) {
  auto* self = static_cast<WebPanelServer*>(httpd_get_global_user_ctx(req->handle));
  esp_err_t rc = ESP_OK;
  if (self != nullptr && self->answerPortalRequest(req, &rc)) {
    return rc;
  }
  markCloseAfterSend(req);
  return finishAndClose(req, httpd_resp_send_err(req, error, "Not found"));
}

bool WebPanelServer::isPortalRequest(httpd_req_t* req) const {
  if (_portal == nullptr || !_portal->isActive()) {
    return false;
  }
  const uint32_t local = socketIpv4(httpd_req_to_sockfd(req), false);
  return local != 0 && local == _portal->apIp();
}

bool WebPanelServer::answerPortalRequest(httpd_req_t* req, esp_err_t* rc) {
  if (!isPortalRequest(req)) {
    return false;
  }
  char host[64] = {0};
  const esp_err_t host_rc = httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host));
  if (host_rc != ESP_OK && host_rc != ESP_ERR_HTTPD_RESULT_TRUNC) {
    host[0] = 0;  // none given
  }
  char* colon = strchr(host, ':');
  if (colon != nullptr) {
    *colon = 0;
  }
  char ap[16];
  formatIpv4(_portal->apIp(), ap, sizeof(ap));
  if (host[0] == 0 || strcmp(host, ap) == 0 || endsWith(host, ".local")) {
    return false;  // asked for the device itself: carry on as usual
  }

  const int fd = httpd_req_to_sockfd(req);
  char location[40];
  if (_portal->isDone(socketIpv4(fd, true))) {
    const bool apple = endsWith(host, "apple.com") || endsWith(host, "appleiphonecell.com");
    for (const ProbeAnswer& probe : kProbeAnswers) {
      if (uriPathIs(req->uri, probe.path) || (apple && probe.body == kAppleSuccess)) {
        httpd_resp_set_status(req, probe.status);
        if (probe.type != nullptr) {
          httpd_resp_set_type(req, probe.type);
        }
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        markCloseAfterSend(req);
        *rc = finishAndClose(req, httpd_resp_send(req, probe.body, HTTPD_RESP_USE_STRLEN));
        return true;
      }
    }
    snprintf(location, sizeof(location), "http://%s/", ap);  // somewhere typed in: the device instead
  } else {
    snprintf(location, sizeof(location), "http://%s/portal", ap);
  }
  *rc = sendRedirect(req, "302 Found", location);
  return true;
}

esp_err_t WebPanelServer::handleFavicon(httpd_req_t* req) {
  httpd_resp_set_type(req, "image/png");
  httpd_resp_set_hdr(req, "Cache-Control", "max-age=86400");
  markCloseAfterSend(req);
  return finishAndClose(req, httpd_resp_send(req,
                                             reinterpret_cast<const char*>(eastmesh_web_assets::kFaviconPng),
                                             eastmesh_web_assets::kFaviconPngLen));
}

esp_err_t WebPanelServer::handleApp(httpd_req_t* req) {
  auto* ctx = static_cast<RouteContext*>(req->user_ctx);
  if (ctx == nullptr || ctx->self == nullptr) {
    return httpd_resp_send_500(req);
  }
  ctx->self->noteActivity();
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  markCloseAfterSend(req);
  return finishAndClose(req, sendGzipPage(req, kCompanionPanelAppGz, kCompanionPanelAppGzLen));
}

esp_err_t WebPanelServer::handleLogin(httpd_req_t* req) {
  auto* ctx = static_cast<RouteContext*>(req->user_ctx);
  if (ctx == nullptr || ctx->self == nullptr || ctx->self->_runner == nullptr) {
    return httpd_resp_send_500(req);
  }

  char* password = allocScratchBuffer(kWebPasswordBufferSize);
  if (password == nullptr) {
    return httpd_resp_send_500(req);
  }

  if (!ctx->self->readRequestBody(req, password, kWebPasswordBufferSize)) {
    freeScratchBuffer(password);
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Bad request");
  }

  if (strcmp(password, ctx->self->_runner->getWebAdminPassword()) != 0) {
    freeScratchBuffer(password);
    WEB_PANEL_LOG("login denied");
    markCloseAfterSend(req);
    return finishAndClose(req, httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Bad password"));
  }

  freeScratchBuffer(password);
  // Several browsers (phone, laptop) use the companion at once: they share the session
  // rather than each sign-in signing the others out. It ends after the idle timeout.
  if (ctx->self->_token[0] == 0) {
    ctx->self->refreshToken();
  }
  ctx->self->noteActivity();
  WEB_PANEL_LOG("login accepted");
  httpd_resp_set_type(req, "text/plain; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  markCloseAfterSend(req);
  return finishAndClose(req, httpd_resp_sendstr(req, ctx->self->_token));
}

esp_err_t WebPanelServer::handleCommand(httpd_req_t* req) {
  auto* ctx = static_cast<RouteContext*>(req->user_ctx);
  if (ctx == nullptr || ctx->self == nullptr || ctx->self->_runner == nullptr) {
    return httpd_resp_send_500(req);
  }
  if (!ctx->self->isAuthorized(req)) {
    markCloseAfterSend(req);
    return finishAndClose(req, httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized"));
  }

  char* command = allocScratchBuffer(kWebCommandBufferSize);
  char* reply = allocScratchBuffer(kWebReplyBufferSize);
  if (command == nullptr || reply == nullptr) {
    freeScratchBuffer(command);
    freeScratchBuffer(reply);
    return httpd_resp_send_500(req);
  }

  if (!ctx->self->readRequestBody(req, command, kWebCommandBufferSize)) {
    freeScratchBuffer(command);
    freeScratchBuffer(reply);
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Bad request");
  }

  ctx->self->noteActivity();
  memset(reply, 0, kWebReplyBufferSize);
  ctx->self->_runner->runWebCommand(command, reply, kWebReplyBufferSize);
  httpd_resp_set_type(req, "text/plain; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  esp_err_t rc = httpd_resp_send(req, reply[0] ? reply : "OK", HTTPD_RESP_USE_STRLEN);
  freeScratchBuffer(command);
  freeScratchBuffer(reply);
  return rc;
}

esp_err_t WebPanelServer::handleFirmwareUpdate(httpd_req_t* req) {
  auto* ctx = static_cast<RouteContext*>(req->user_ctx);
  if (ctx == nullptr || ctx->self == nullptr || ctx->self->_runner == nullptr) {
    return httpd_resp_send_500(req);
  }
  if (!ctx->self->isAuthorized(req)) {
    markCloseAfterSend(req);
    return finishAndClose(req, httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized"));
  }
  if (req->content_len <= 0) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing firmware body");
  }

  char md5[33] = {0};
  if (httpd_req_get_hdr_value_str(req, "X-Firmware-MD5", md5, sizeof(md5)) == ESP_OK && md5[0] != 0) {
    if (!Update.setMD5(md5)) {
      return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid firmware MD5");
    }
  }

  if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
    Update.printError(Serial);
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Firmware update could not begin");
  }

  uint8_t* chunk = reinterpret_cast<uint8_t*>(allocScratchBuffer(kWebFirmwareChunkSize));
  if (chunk == nullptr) {
    Update.abort();
    return httpd_resp_send_500(req);
  }

  int remaining = req->content_len;
  bool ok = true;
  while (remaining > 0) {
    const int to_read = remaining > static_cast<int>(kWebFirmwareChunkSize)
      ? static_cast<int>(kWebFirmwareChunkSize)
      : remaining;
    const int read = httpd_req_recv(req, reinterpret_cast<char*>(chunk), to_read);
    if (read <= 0) {
      ok = false;
      break;
    }
    if (Update.write(chunk, read) != static_cast<size_t>(read)) {
      Update.printError(Serial);
      ok = false;
      break;
    }
    remaining -= read;
  }
  freeScratchBuffer(chunk);

  if (!ok || remaining != 0) {
    Update.abort();
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Firmware upload failed");
  }
  if (!Update.end(true)) {
    Update.printError(Serial);
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Firmware update failed");
  }

  ctx->self->noteActivity();
  httpd_resp_set_type(req, "text/plain; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  esp_err_t rc = httpd_resp_send(req, "OK", HTTPD_RESP_USE_STRLEN);
  if (rc == ESP_OK) {
    xTaskCreate(rebootAfterFirmwareUpdateTask, "web-fw-reboot", 2048, nullptr, 1, nullptr);
  }
  return rc;
}

#ifndef FARSCAPE_API_REPLY_SIZE
  #define FARSCAPE_API_REPLY_SIZE 8192
#endif
#ifndef FARSCAPE_API_BODY_SIZE
  #define FARSCAPE_API_BODY_SIZE 640
#endif
esp_err_t WebPanelServer::handleFarscapeApi(httpd_req_t* req) {
  auto* ctx = static_cast<RouteContext*>(req->user_ctx);
  if (ctx == nullptr || ctx->self == nullptr || ctx->self->_runner == nullptr) {
    return httpd_resp_send_500(req);
  }
  if (!ctx->self->isAuthorized(req)) {
    markCloseAfterSend(req);
    return finishAndClose(req, httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized"));
  }
  const bool is_post = req->method == HTTP_POST;
  if (is_post && req->content_len >= static_cast<int>(FARSCAPE_API_BODY_SIZE)) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Request too large");
  }

  char query[kWebQueryBufferSize];
  query[0] = 0;
  const size_t query_len = httpd_req_get_url_query_len(req);
  if (query_len > 0 && query_len < sizeof(query)) {
    httpd_req_get_url_query_str(req, query, sizeof(query));
  }
  char op[24];
  if (httpd_query_key_value(query, "op", op, sizeof(op)) != ESP_OK) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing op");
  }

  char* body = allocScratchBuffer(FARSCAPE_API_BODY_SIZE);
  char* reply = allocScratchBuffer(FARSCAPE_API_REPLY_SIZE);
  if (body == nullptr || reply == nullptr) {
    freeScratchBuffer(body);
    freeScratchBuffer(reply);
    return httpd_resp_send_500(req);
  }
  body[0] = 0;
  size_t body_len = 0;
  if (is_post && req->content_len > 0) {
    if (!ctx->self->readRequestBody(req, body, FARSCAPE_API_BODY_SIZE)) {
      freeScratchBuffer(body);
      freeScratchBuffer(reply);
      return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Bad request");
    }
    body_len = static_cast<size_t>(req->content_len);
  }

  ctx->self->noteActivity();
  reply[0] = 0;
  int status = 200;
  const bool handled =
      ctx->self->_runner->handleWebApi(is_post, op, query, body, body_len, reply, FARSCAPE_API_REPLY_SIZE, &status);
  esp_err_t rc;
  if (!handled) {
    rc = httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Unknown op");
  } else {
    switch (status) {
      case 200: break;
      case 400: httpd_resp_set_status(req, "400 Bad Request"); break;
      case 404: httpd_resp_set_status(req, "404 Not Found"); break;
      case 409: httpd_resp_set_status(req, "409 Conflict"); break;
      case 503: httpd_resp_set_status(req, "503 Service Unavailable"); break;
      default: httpd_resp_set_status(req, "500 Internal Server Error"); break;
    }
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    rc = httpd_resp_send(req, reply[0] ? reply : "{}", HTTPD_RESP_USE_STRLEN);
  }
  freeScratchBuffer(body);
  freeScratchBuffer(reply);
  return rc;
}

esp_err_t WebPanelServer::sendEinkSignIn(httpd_req_t* req, const char* error) {
  char* page = allocScratchBuffer(kEinkSignInSize);
  if (page == nullptr) {
    return httpd_resp_send_500(req);
  }
  const size_t len = eink::renderSignIn(error, page, kEinkSignInSize);
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  markCloseAfterSend(req);
  esp_err_t rc = httpd_resp_send(req, page, len);
  freeScratchBuffer(page);
  return finishAndClose(req, rc);
}

esp_err_t WebPanelServer::handleEinkCss(httpd_req_t* req) {
  httpd_resp_set_type(req, "text/css; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "max-age=86400");
  markCloseAfterSend(req);
  return finishAndClose(req, httpd_resp_send(req, eink::kStyle, HTTPD_RESP_USE_STRLEN));
}

esp_err_t WebPanelServer::handleEink(httpd_req_t* req) {
  auto* ctx = static_cast<RouteContext*>(req->user_ctx);
  if (ctx == nullptr || ctx->self == nullptr || ctx->self->_runner == nullptr) {
    return httpd_resp_send_500(req);
  }
  WebPanelServer* self = ctx->self;
  if (!self->hasSessionCookie(req)) {
    return self->sendEinkSignIn(req, nullptr);
  }
  char query[kWebQueryBufferSize];
  query[0] = 0;
  const size_t query_len = httpd_req_get_url_query_len(req);
  if (query_len > 0 && query_len < sizeof(query)) {
    httpd_req_get_url_query_str(req, query, sizeof(query));
  }
  char* page = allocScratchBuffer(kEinkReplySize);
  if (page == nullptr) {
    return httpd_resp_send_500(req);
  }
  self->noteActivity();
  page[0] = 0;
  int status = 200;
  esp_err_t rc;
  if (!self->_runner->handleEink(WebPanelCommandRunner::EinkPage, query, nullptr, self->_token, page, kEinkReplySize,
                                 &status)) {
    rc = httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Not found");
  } else {
    if (status == 503) httpd_resp_set_status(req, "503 Service Unavailable");
    httpd_resp_set_type(req, status == 200 ? "text/html; charset=utf-8" : "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    rc = httpd_resp_send(req, page, HTTPD_RESP_USE_STRLEN);
  }
  freeScratchBuffer(page);
  return rc;
}

esp_err_t WebPanelServer::handleEinkStamp(httpd_req_t* req) {
  auto* ctx = static_cast<RouteContext*>(req->user_ctx);
  if (ctx == nullptr || ctx->self == nullptr || ctx->self->_runner == nullptr) {
    return httpd_resp_send_500(req);
  }
  WebPanelServer* self = ctx->self;
  if (!self->hasSessionCookie(req)) {
    return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
  }
  char query[kWebQueryBufferSize];
  query[0] = 0;
  const size_t query_len = httpd_req_get_url_query_len(req);
  if (query_len > 0 && query_len < sizeof(query)) {
    httpd_req_get_url_query_str(req, query, sizeof(query));
  }
  self->noteActivity();
  char stamp[64];
  stamp[0] = 0;
  int status = 200;
  if (!self->_runner->handleEink(WebPanelCommandRunner::EinkStamp, query, nullptr, self->_token, stamp, sizeof(stamp),
                                 &status) || status != 200) {
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Try again");
  }
  httpd_resp_set_type(req, "text/plain; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, stamp, HTTPD_RESP_USE_STRLEN);
}

esp_err_t WebPanelServer::handleEinkPost(httpd_req_t* req) {
  auto* ctx = static_cast<RouteContext*>(req->user_ctx);
  if (ctx == nullptr || ctx->self == nullptr || ctx->self->_runner == nullptr) {
    return httpd_resp_send_500(req);
  }
  WebPanelServer* self = ctx->self;
  if (req->content_len <= 0 || req->content_len >= static_cast<int>(kEinkBodySize)) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Bad request");
  }
  char* body = allocScratchBuffer(kEinkBodySize);
  if (body == nullptr) {
    return httpd_resp_send_500(req);
  }
  if (!self->readRequestBody(req, body, kEinkBodySize)) {
    freeScratchBuffer(body);
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Bad request");
  }

  char field[kWebPasswordBufferSize];
  if (eink::formValue(body, "a", field, sizeof(field)) && strcmp(field, "login") == 0) {
    const bool ok = eink::formValue(body, "password", field, sizeof(field)) &&
                    strcmp(field, self->_runner->getWebAdminPassword()) == 0;
    memset(body, 0, kEinkBodySize);
    memset(field, 0, sizeof(field));
    freeScratchBuffer(body);
    if (!ok) {
      WEB_PANEL_LOG("e-reader login denied");
      return self->sendEinkSignIn(req, "Wrong password");
    }
    if (self->_token[0] == 0) {
      self->refreshToken();  // shared with the full page's session, as there
    }
    self->noteActivity();
    char cookie[96];
    snprintf(cookie, sizeof(cookie), "%s=%s; Path=/; HttpOnly; SameSite=Strict", kSessionCookie, self->_token);
    httpd_resp_set_status(req, "303 See Other");
    httpd_resp_set_hdr(req, "Location", "/eink");
    httpd_resp_set_hdr(req, "Set-Cookie", cookie);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    markCloseAfterSend(req);
    return finishAndClose(req, httpd_resp_send(req, "", 0));
  }

  // Forms carry the session too (k), so another site can't post them with the cookie.
  if (!self->hasSessionCookie(req) || !eink::formValue(body, "k", field, sizeof(field)) ||
      strcmp(field, self->_token) != 0) {
    freeScratchBuffer(body);
    return self->sendEinkSignIn(req, "Sign in again to send.");
  }
  char* page = allocScratchBuffer(kEinkReplySize);
  if (page == nullptr) {
    freeScratchBuffer(body);
    return httpd_resp_send_500(req);
  }
  self->noteActivity();
  page[0] = 0;
  int status = 200;
  esp_err_t rc;
  if (!self->_runner->handleEink(WebPanelCommandRunner::EinkPost, "", body, self->_token, page, kEinkReplySize,
                                 &status)) {
    rc = httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Not found");
  } else if (status == 303) {
    httpd_resp_set_status(req, "303 See Other");
    httpd_resp_set_hdr(req, "Location", page);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    rc = httpd_resp_send(req, "", 0);
  } else {
    if (status == 503) httpd_resp_set_status(req, "503 Service Unavailable");
    httpd_resp_set_type(req, status == 200 ? "text/html; charset=utf-8" : "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    rc = httpd_resp_send(req, page, HTTPD_RESP_USE_STRLEN);
  }
  freeScratchBuffer(page);
  freeScratchBuffer(body);
  return rc;
}

bool WebPanelServer::hasSessionCookie(httpd_req_t* req) const {
  if (_token[0] == 0) {
    return false;
  }
  char cookies[256];
  const size_t len = httpd_req_get_hdr_value_len(req, "Cookie");
  if (len == 0 || len >= sizeof(cookies) ||
      httpd_req_get_hdr_value_str(req, "Cookie", cookies, sizeof(cookies)) != ESP_OK) {
    return false;
  }
  const size_t name_len = strlen(kSessionCookie);
  for (const char* p = cookies; *p != 0;) {
    while (*p == ' ' || *p == ';') p++;
    const char* end = strchr(p, ';');
    if (end == nullptr) end = p + strlen(p);
    if (strncmp(p, kSessionCookie, name_len) == 0 && p[name_len] == '=') {
      const char* value = p + name_len + 1;
      return static_cast<size_t>(end - value) == strlen(_token) && strncmp(value, _token, end - value) == 0;
    }
    p = end;
  }
  return false;
}

bool WebPanelServer::readRequestBody(httpd_req_t* req, char* buffer, size_t buffer_size) const {
  if (req == nullptr || buffer == nullptr || buffer_size == 0 || req->content_len <= 0 ||
      req->content_len >= static_cast<int>(buffer_size)) {
    return false;
  }

  int remaining = req->content_len;
  int offset = 0;
  while (remaining > 0) {
    int read = httpd_req_recv(req, &buffer[offset], remaining);
    if (read <= 0) {
      return false;
    }
    offset += read;
    remaining -= read;
  }
  buffer[offset] = 0;
  return true;
}

void WebPanelServer::refreshToken() {
  uint8_t token[16];
  esp_fill_random(token, sizeof(token));
  bytesToHexUpper(token, sizeof(token), _token, sizeof(_token));
}

bool WebPanelServer::isAuthorized(httpd_req_t* req) const {
  if (_token[0] == 0) {
    return false;
  }
  char token[40];
  if (httpd_req_get_hdr_value_str(req, "X-Auth-Token", token, sizeof(token)) != ESP_OK) {
    return false;
  }
  return strcmp(token, _token) == 0;
}

void WebPanelServer::noteActivity() {
  _last_activity_ms = millis();
}

#else

WebPanelServer::WebPanelServer()
    : _runner(nullptr), _portal(nullptr) {
}

void WebPanelServer::setCommandRunner(WebPanelCommandRunner* runner) {
  _runner = runner;
}

bool WebPanelServer::start() {
  return false;
}

void WebPanelServer::stop(bool) {
}

bool WebPanelServer::isRunning() const {
  return false;
}

bool WebPanelServer::hasSessionToken() const {
  return false;
}

bool WebPanelServer::shouldAutoLock(unsigned long) const {
  return false;
}

void WebPanelServer::lockSession() {
}

bool WebPanelServer::isIdle(unsigned long, unsigned long) const {
  return true;
}

bool WebPanelServer::isHeapStarved() {
  return false;
}

void WebPanelServer::noteRestart() {
}

#endif
