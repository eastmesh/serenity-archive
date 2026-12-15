#pragma once

#include <stddef.h>

#if defined(ESP_PLATFORM)
  #include <WiFi.h>
  #if defined(WITH_MQTT_UPLINK) && !defined(WITH_WEB_PANEL)
    #define WITH_WEB_PANEL 1
  #endif
  #if WITH_WEB_PANEL
    #include <esp_http_server.h>
  #endif
#endif

class WebPanelCommandRunner {
public:
  virtual ~WebPanelCommandRunner() = default;
  virtual void runWebCommand(const char* command, char* reply, size_t reply_size) = 0;
  virtual const char* getWebAdminPassword() const = 0;
  // JSON API for builds that serve their own pages (FARSCAPE_COMPANION). Called on the
  // httpd task for GET and POST /api/farscape?op=<op>; the reply is JSON written into
  // `reply`. Return false for an unknown op. `status` defaults to 200.
  virtual bool handleWebApi(bool is_post, const char* op, const char* query, const char* body, size_t body_len,
                            char* reply, size_t reply_size, int* status) {
    (void)is_post; (void)op; (void)query; (void)body; (void)body_len; (void)reply; (void)reply_size; (void)status;
    return false;
  }
  // The e-reader page (/eink), for builds that serve one. Called on the httpd task once the request
  // is signed in. `what` is one of the Eink* values; `token` is the session, for the page's forms.
  // Writes HTML into `reply`, or for status 303 the address to go to. Return false if there's no such page.
  enum { EinkPage = 0, EinkStamp = 1, EinkPost = 2 };
  virtual bool handleEink(int what, const char* query, const char* body, const char* token, char* reply,
                          size_t reply_size, int* status) {
    (void)what; (void)query; (void)body; (void)token; (void)reply; (void)reply_size; (void)status;
    return false;
  }
  // True when the hidden /mqtt page is turned on (FARSCAPE_MQTT_BRIDGE builds). Called on the httpd task.
  virtual bool isMqttPageOn() const { return false; }
};

class CaptivePortal;

class WebPanelServer {
public:
  WebPanelServer();

  void setCommandRunner(WebPanelCommandRunner* runner);
  void setCaptivePortal(CaptivePortal* portal) { _portal = portal; }
  bool start();
  void stop(bool clear_session = true);
  bool isRunning() const;
  bool hasSessionToken() const;
  bool shouldAutoLock(unsigned long now_ms) const;
  void lockSession();
  // True when no request has touched the panel for quiet_ms (or ever).
  bool isIdle(unsigned long now_ms, unsigned long quiet_ms) const;
  // True when the largest internal heap block is too small to serve requests.
  static bool isHeapStarved();
  void noteRestart();
#if defined(ESP_PLATFORM) && WITH_WEB_PANEL
  unsigned int startDeferredCount() const { return _start_deferred_count; }
  unsigned int restartCount() const { return _restart_count; }
#else
  unsigned int startDeferredCount() const { return 0; }
  unsigned int restartCount() const { return 0; }
#endif

private:
#if defined(ESP_PLATFORM) && WITH_WEB_PANEL
  struct RouteContext {
    WebPanelServer* self;
  };

  WebPanelCommandRunner* _runner;
  CaptivePortal* _portal;
  httpd_handle_t _server;
  char _token[33];
  volatile unsigned long _last_activity_ms;  // written by the httpd task, read by the main loop
  unsigned int _start_deferred_count;
  unsigned int _restart_count;
  RouteContext _route_context;

  static esp_err_t handleIndex(httpd_req_t* req);
  static esp_err_t handleFavicon(httpd_req_t* req);
  static esp_err_t handleApp(httpd_req_t* req);
  static esp_err_t handleLogin(httpd_req_t* req);
  static esp_err_t handleCommand(httpd_req_t* req);
  static esp_err_t handleFirmwareUpdate(httpd_req_t* req);
  static esp_err_t handleFarscapeApi(httpd_req_t* req);
  static esp_err_t handleEink(httpd_req_t* req);
  static esp_err_t handleEinkPost(httpd_req_t* req);
  static esp_err_t handleEinkStamp(httpd_req_t* req);
  static esp_err_t handleEinkCss(httpd_req_t* req);
  static esp_err_t handlePortal(httpd_req_t* req);
  static esp_err_t handlePortalDone(httpd_req_t* req);
  static esp_err_t handleMqtt(httpd_req_t* req);
  static esp_err_t handleNotFound(httpd_req_t* req, httpd_err_code_t error);

  // Captive portal: true when the request came over the open setup network while the portal runs.
  bool isPortalRequest(httpd_req_t* req) const;
  // A request on the setup network for another site's address (a phone's connectivity check,
  // or a name typed in): answered here, as handled. False to carry on as usual.
  bool answerPortalRequest(httpd_req_t* req, esp_err_t* rc);

  bool readRequestBody(httpd_req_t* req, char* buffer, size_t buffer_size) const;
  void refreshToken();
  bool isAuthorized(httpd_req_t* req) const;
  bool hasSessionCookie(httpd_req_t* req) const;
  esp_err_t sendEinkSignIn(httpd_req_t* req, const char* error);
  void noteActivity();
#else
  WebPanelCommandRunner* _runner;
  CaptivePortal* _portal;
#endif
};
