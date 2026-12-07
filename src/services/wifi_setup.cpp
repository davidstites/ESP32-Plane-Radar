#include "services/wifi_setup.h"

#include <WiFi.h>
#include <WiFiManager.h>

#include <cstdio>
#include <cstring>

#include <Preferences.h>
#include <cerrno>
#include <esp_heap_caps.h>
#include <lwip/sockets.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_wifi.h>

#ifdef WM_MDNS
#include <ESPmDNS.h>
#endif

#include "config.h"
#include "bmp_writer/bmp_writer.h"
#include "hardware/boot_button.h"
#include "hardware/tcp_connection.h"
#include "info_page/info_page.h"
#include "services/crash_log.h"
#include "services/ota_service.h"
#include "services/portal_style.h"
#include "services/radar_location.h"
#include "services/setup_session.h"
#include "setup_link/setup_link.h"
#include "ui/radar_display.h"
#include "ui/radar_range.h"
#include "ui/radar_theme.h"
#include "ui/status_screens.h"

namespace {

/** Separate from planeradar prefs (rangeInit) to avoid NVS handle conflicts. */
constexpr char kWifiPrefsNamespace[] = "wifi";
constexpr char kPrefsForcePortalKey[] = "portal";

bool s_force_config_portal = false;
WiFiManager s_wm;
bool s_wm_configured = false;

void ensureWifiManager();
void startLanWebPortal();
void stopLanWebPortal();
bool wifiLinkUp();

constexpr int kCoordParamLen = 20;
constexpr char kCoordInputAttrs[] =
    " type=\"number\" step=\"0.000001\"";

// What the lat/lon fields were prefilled with: unchanged values must not be saved, or the
// first Wi-Fi save would store the default location as if the user had chosen it.
char s_lat_prefill[kCoordParamLen + 1] = "";
char s_lon_prefill[kCoordParamLen + 1] = "";

// Shown at the top of the parameters page while on the LAN; empty otherwise.
char s_location_link_html[256] = "";
WiFiManagerParameter s_param_location_link(s_location_link_html);

WiFiManagerParameter s_param_adv_open(
    "<details class=\"adv\"><summary>Advanced: coordinates</summary>");
WiFiManagerParameter s_param_adv_close("</details>");

// WiFiManager puts a <br/> before inputs, not before labels, so a label-first field that
// follows a checkbox would run onto the checkbox's line without this.
WiFiManagerParameter s_param_break("<br/>");

WiFiManagerParameter s_param_lat("radar_lat", "Latitude (deg)", "0",
                                kCoordParamLen, kCoordInputAttrs);
WiFiManagerParameter s_param_lon("radar_lon", "Longitude (deg)", "0",
                                kCoordParamLen, kCoordInputAttrs);

constexpr int kRangeParamLen = 8;
constexpr char kRangeInputAttrs[] = " type=\"number\" step=\"any\" min=\"1\" max=\"25\"";

// What the range field was prefilled with: if it comes back unchanged the user did not edit
// it, and re-parsing the rounded text would drift the range (or reinterpret it after a units change).
char s_range_prefill[kRangeParamLen + 1] = "";

WiFiManagerParameter s_param_range("radar_range", "Radar range (1 to 25, in the units above)", "10",
                                   kRangeParamLen, kRangeInputAttrs);

// The unit is a plain <select>: WiFiManager has no select parameter, so the field is raw HTML
// with the saved unit marked selected, and the submitted value is read from the request.
constexpr char kUnitFieldName[] = "dist_unit";
char s_unit_field_html[320] = "";
WiFiManagerParameter s_param_unit(s_unit_field_html);

char s_runways_checkbox_attrs[32] = "type=\"checkbox\"";
WiFiManagerParameter s_param_runways("show_runways", "Show airport runways", "T", 2,
                                     s_runways_checkbox_attrs, WFM_LABEL_AFTER);

char s_precip_checkbox_attrs[32] = "type=\"checkbox\"";
WiFiManagerParameter s_param_precip("show_precip", "Show NEXRAD precipitation (US only)", "T", 2,
                                    s_precip_checkbox_attrs, WFM_LABEL_AFTER);

/** Builds the "set location" link (HTML-escaped) or clears it when there is no LAN address. */
void refreshLocationLink() {
  char url[160];
  if (!services::setup::url(url, sizeof(url))) {
    s_location_link_html[0] = '\0';
    return;
  }
  size_t n = snprintf(s_location_link_html, sizeof(s_location_link_html),
                      "<p><a href=\"");
  for (const char* c = url; *c != '\0' && n + 8 < sizeof(s_location_link_html); ++c) {
    n += snprintf(s_location_link_html + n, sizeof(s_location_link_html) - n,
                  *c == '&' ? "&amp;" : "%c", *c);
  }
  snprintf(s_location_link_html + n, sizeof(s_location_link_html) - n,
           "\">Set location with address search</a></p>");
}

void refreshPortalParamValues() {
  refreshLocationLink();
  char lat_buf[kCoordParamLen + 1];
  char lon_buf[kCoordParamLen + 1];
  snprintf(lat_buf, sizeof(lat_buf), "%.6f", services::location::lat());
  snprintf(lon_buf, sizeof(lon_buf), "%.6f", services::location::lon());
  strncpy(s_lat_prefill, lat_buf, sizeof(s_lat_prefill));
  strncpy(s_lon_prefill, lon_buf, sizeof(s_lon_prefill));
  s_param_lat.setValue(lat_buf, kCoordParamLen);
  s_param_lon.setValue(lon_buf, kCoordParamLen);
  char range_buf[kRangeParamLen + 1];
  ui::radar::formatRangeForPortal(range_buf, sizeof(range_buf));
  strncpy(s_range_prefill, range_buf, sizeof(s_range_prefill));
  s_param_range.setValue(range_buf, kRangeParamLen);
  const bool nautical = ui::radar::distanceUnit() == radar_geo::DistanceUnit::kNauticalMiles;
  snprintf(s_unit_field_html, sizeof(s_unit_field_html),
           "<label for=\"%s\">Distance units</label>"
           "<select id=\"%s\" name=\"%s\">"
           "<option value=\"sm\"%s>Statute miles (sm)</option>"
           "<option value=\"nm\"%s>Nautical miles (nm)</option></select>",
           kUnitFieldName, kUnitFieldName, kUnitFieldName, nautical ? "" : " selected",
           nautical ? " selected" : "");
  snprintf(s_runways_checkbox_attrs, sizeof(s_runways_checkbox_attrs),
           "type=\"checkbox\"%s", ui::radar::showRunways() ? " checked" : "");
  s_param_runways.setValue("T", 2);
  snprintf(s_precip_checkbox_attrs, sizeof(s_precip_checkbox_attrs),
           "type=\"checkbox\"%s", ui::radar::showPrecip() ? " checked" : "");
  s_param_precip.setValue("T", 2);
}

void onPortalParamsSaved() {
  if ((strcmp(s_param_lat.getValue(), s_lat_prefill) != 0 ||
       strcmp(s_param_lon.getValue(), s_lon_prefill) != 0) &&
      !services::location::saveFromStrings(s_param_lat.getValue(),
                                           s_param_lon.getValue())) {
    Serial.println("Invalid lat/lon in portal — keeping previous location");
  }
  ui::radar::saveUnitFromPortal(s_wm.server->arg(kUnitFieldName).c_str());
  if (strcmp(s_param_range.getValue(), s_range_prefill) != 0) {
    ui::radar::saveRangeFromPortal(s_param_range.getValue());
  }
  ui::radar::saveRunwaysFromPortal(s_param_runways.getValue());
  ui::radar::savePrecipFromPortal(s_param_precip.getValue());

  refreshPortalParamValues();
}

void attachPortalParams(WiFiManager& wm) {
  refreshPortalParamValues();
  wm.addParameter(&s_param_location_link);
  wm.addParameter(&s_param_adv_open);
  wm.addParameter(&s_param_lat);
  wm.addParameter(&s_param_lon);
  wm.addParameter(&s_param_adv_close);
  wm.addParameter(&s_param_unit);
  wm.addParameter(&s_param_break);
  wm.addParameter(&s_param_range);
  wm.addParameter(&s_param_runways);
  wm.addParameter(&s_param_precip);
  wm.setSaveParamsCallback(onPortalParamsSaved);
}

void markForceConfigPortal() {
  s_force_config_portal = true;
  Preferences prefs;
  if (!prefs.begin(kWifiPrefsNamespace, false)) {
    return;
  }
  prefs.putBool(kPrefsForcePortalKey, true);
  prefs.end();
}

bool consumeForceConfigPortal() {
  if (s_force_config_portal) {
    s_force_config_portal = false;
    Preferences prefs;
    if (prefs.begin(kWifiPrefsNamespace, false)) {
      prefs.remove(kPrefsForcePortalKey);
      prefs.end();
    }
    return true;
  }

  Preferences prefs;
  if (!prefs.begin(kWifiPrefsNamespace, true)) {
    return false;
  }
  const bool pending = prefs.getBool(kPrefsForcePortalKey, false);
  prefs.end();
  if (!pending) {
    return false;
  }

  if (prefs.begin(kWifiPrefsNamespace, false)) {
    prefs.remove(kPrefsForcePortalKey);
    prefs.end();
  }
  return true;
}

bool storedWifiCredentials() {
  wifi_mode_t mode = WIFI_MODE_NULL;
  if (esp_wifi_get_mode(&mode) != ESP_OK || mode == WIFI_MODE_NULL) {
    WiFi.mode(WIFI_STA);
    delay(50);
  }

  wifi_config_t conf = {};
  if (esp_wifi_get_config(WIFI_IF_STA, &conf) != ESP_OK) {
    return false;
  }
  return conf.sta.ssid[0] != '\0';
}

void eraseWifiCredentials() {
  stopLanWebPortal();
  WiFi.setAutoReconnect(false);
  WiFi.mode(WIFI_OFF);
  delay(100);

  ensureWifiManager();
  WiFi.persistent(true);
  s_wm.resetSettings();
  s_wm.erase();
  WiFi.disconnect(true, true);
  // Leave persistence on: the core picks flash or RAM storage when Wi-Fi next initialises
  // (from this flag), so turning it off here made the portal's Wi-Fi RAM-only and the
  // credentials entered after a reset were lost on reboot.
  WiFi.persistent(true);

  WiFi.mode(WIFI_OFF);
  delay(100);
}

void resetWifiCredentials() {
  markForceConfigPortal();
  eraseWifiCredentials();
  services::location::clear();
  ui::radar::unitsReset();
  Serial.println("WiFi credentials, location, and units cleared");
}

void onConfigPortalApStarted(WiFiManager*) {
  WiFi.setTxPower(WIFI_POWER_8_5dBm);
  statusScreenPortal();
#ifdef WM_MDNS
  if (MDNS.begin(config::kPortalHostname)) {
    MDNS.addService("http", "tcp", 80);
    Serial.printf("Setup portal: http://%s.local (or http://%s)\n",
                  config::kPortalHostname, config::kPortalIp);
  } else {
    Serial.printf("Setup portal: http://%s (mDNS unavailable)\n", config::kPortalIp);
  }
#else
  Serial.printf("Setup portal: http://%s\n", config::kPortalIp);
#endif
}

bool wifiLinkUp() {
  return WiFi.status() == WL_CONNECTED &&
         WiFi.localIP() != IPAddress(0, 0, 0, 0);
}

/** GET /location?lat=&lon=&token= from the hosted setup page (runs inside s_wm.process()). */
void handleLocationRoute() {
  const String lat = s_wm.server->arg("lat");
  const String lon = s_wm.server->arg("lon");
  const String token = s_wm.server->arg("token");
  const char* message = "";
  const int status =
      services::setup::handleLocation(token.c_str(), lat.c_str(), lon.c_str(), &message);
  if (status == 200) {
    // Keep the portal's lat/lon fields and their prefill in step with the saved location.
    refreshPortalParamValues();
  }
  String page =
      "<!doctype html><meta charset=\"utf-8\">"
      "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
      "<title>Plane Radar</title>";
  page += services::portal::kStandalonePageBaseHtml;
  page += services::portal::kPortalHeadHtml;
  page += "<body><div class=\"wrap\"><h2>";
  page += message;
  page += "</h2></div></body>";
  s_wm.server->sendHeader("Cache-Control", "no-store");
  s_wm.server->send(status, "text/html", page);
}

void handleCrashLogRoute() {
  char json[512];
  if (services::crash_log::reportJson(json, sizeof(json)) == 0) {
    s_wm.server->send(500, "text/plain", "report too large");
    return;
  }
  s_wm.server->sendHeader("Cache-Control", "no-store");
  s_wm.server->send(200, "application/json", json);
}

/**
 * GET /info. Replaces WiFiManager's page of the same name (our route is registered first and
 * the web server takes the first match): it adds our build number and leaves out chip, flash
 * and library-version details.
 */
// One-time token the /info page embeds in its reset form. A page on another site can POST to
// the device without a preflight but cannot read /info, so it cannot know the token.
char s_reset_token[setup_link::kTokenLen + 1] = "";

void handleInfoRoute() {
  const String ip = WiFi.localIP().toString();
  const String gateway = WiFi.gatewayIP().toString();
  const String subnet = WiFi.subnetMask().toString();
  const String dns = WiFi.dnsIP().toString();
  const String mac = WiFi.macAddress();
  const String bssid = WiFi.BSSIDstr();
  const String ssid = WiFi.SSID();
  const String apIp = WiFi.softAPIP().toString();
  const String apMac = WiFi.softAPmacAddress();

  info_page::Info info{};
  info.build = config::kFirmwareBuild;
  info.slot = services::ota::runningSlotLabel();
  info.resetReason = services::crash_log::lastResetReason();
  info.uptimeSec = static_cast<uint32_t>(esp_timer_get_time() / 1000000);
  info.heapFree = ESP.getFreeHeap();
  info.heapLowest = ESP.getMinFreeHeap();
  info.connected = wifiLinkUp();
  info.ssid = ssid.isEmpty() ? nullptr : ssid.c_str();
  info.rssi = WiFi.RSSI();
  info.ip = ip.c_str();
  info.gateway = gateway.c_str();
  info.subnet = subnet.c_str();
  info.dns = dns.c_str();
  info.hostname = WiFi.getHostname();
  info.mac = mac.c_str();
  info.bssid = bssid.c_str();
  info.apActive = (WiFi.getMode() & WIFI_MODE_AP) != 0;
  info.apIp = apIp.c_str();
  info.apMac = apMac.c_str();
  info.apHostname = WiFi.softAPgetHostname();

  char sections[1536];
  if (info_page::formatInfoSections(info, sections, sizeof(sections)) == 0) {
    s_wm.server->send(500, "text/plain", "page too large");
    return;
  }
  String page =
      "<!doctype html><meta charset=\"utf-8\">"
      "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
      "<title>Plane Radar</title>";
  page += services::portal::kStandalonePageBaseHtml;
  page += services::portal::kPortalHeadHtml;
  page += "<body><div class=\"wrap\"><h2>Plane Radar</h2>";
  page += sections;
  page += "<form method=\"get\" action=\"/screenshot.bmp\" target=\"_blank\"><button>Screenshot</button></form>";
  setup_link::makeToken(esp_random(), s_reset_token);
  page +=
      "<form method=\"post\" action=\"/reset-wifi\" onsubmit=\"return confirm('Reset Wi-Fi, "
      "location and units? The radar restarts into setup.')\">"
      "<input type=\"hidden\" name=\"token\" value=\"";
  page += s_reset_token;
  page += "\"><button class=\"D\">Reset Wi-Fi, location and units</button></form>";
  page += "</div></body>";
  s_wm.server->sendHeader("Cache-Control", "no-store");
  s_wm.server->send(200, "text/html", page);
}

/**
 * POST /reset-wifi from the /info page's button: the same reset as the 3 s button hold (Wi-Fi,
 * location and units), then reboot into setup. It needs the token the last /info page carried;
 * the token is spent by any attempt, so a wrong guess costs a reload.
 */
void handleResetWifiRoute() {
  const bool allowed = setup_link::tokenMatches(s_reset_token, s_wm.server->arg("token").c_str());
  s_reset_token[0] = '\0';
  if (!allowed) {
    s_wm.server->send(403, "text/plain", "Reload /info and try again");
    return;
  }
  s_wm.server->sendHeader("Cache-Control", "no-store");
  s_wm.server->send(200, "text/html",
                    "<!doctype html><meta charset=\"utf-8\"><title>Plane Radar</title>"
                    "<body><h2>Resetting. The radar restarts into setup.</h2></body>");
  wifiResetCredentialsAndReboot();
}

/**
 * WiFiManager routes we do not use, answered with 404 (ours registers first and the server
 * takes the first match):
 * - /update and /u, the browser firmware upload, write any image to flash with no signature
 *   check; updates go through the signed OTA manifest. Ours has no upload function, so the
 *   server also discards the file the library would have flashed.
 * - /restart, /erase, /exit and /close are unauthenticated GETs that reboot, wipe the Wi-Fi
 *   config, or leave the portal. The reset button on /info replaces /erase.
 */
/**
 * Non-blocking socket writer for the screenshot. WiFiClient::write() can block ~10 s on a silent
 * peer (10 retries x 1 s select, restarted whenever any bytes go out), which would outlast the 5 s
 * loop watchdog on an unconfirmed OTA build. Each call here waits at most kSelectWaitUs.
 */
class ScreenshotSink : public bmp_writer::StreamSink {
 public:
  explicit ScreenshotSink(WiFiClient client) : client_(client) {}
  WiFiClient& client() { return client_; }

  int tryWrite(const uint8_t* data, size_t len) override {
    const int fd = client_.fd();
    if (fd < 0 || services::ota::checkRunning()) {
      return -1;  // a connection error, or an OTA check started: give the TLS handshake its heap
    }
    fd_set writable;
    FD_ZERO(&writable);
    FD_SET(fd, &writable);
    timeval wait{0, kSelectWaitUs};
    const int ready = select(fd + 1, nullptr, &writable, nullptr, &wait);
    if (ready < 0) {
      return -1;
    }
    if (ready == 0) {
      return 0;
    }
    const int sent = send(fd, data, len, MSG_DONTWAIT);
    if (sent > 0) {
      return sent;
    }
    return (sent < 0 && errno == EAGAIN) ? 0 : -1;
  }
  int pendingBytes() override {
    const int fd = client_.fd();
    if (fd < 0 || services::ota::checkRunning()) {
      return -1;  // same rule as tryWrite()
    }
    const int unacked = tcpUnackedBytes(fd);
    if (unacked > 0) {
      delay(kDrainWaitMs);
    }
    return unacked;
  }
  uint32_t nowMs() override { return millis(); }
  void tick() override { services::ota::feedLoopWdtIfArmed(); }

 private:
  static constexpr long kSelectWaitUs = 100000;
  static constexpr uint32_t kDrainWaitMs = 10;
  WiFiClient client_;
};

/**
 * GET /screenshot.bmp: the radar frame on the panel right now, streamed from the frame sprite a
 * row at a time (nothing is copied or kept). This runs inside loop() via s_wm.process(), so the
 * sprite cannot change mid-send; the redraw is simply paused until the send ends. The whole
 * image goes out in this one call: spreading it over loop passes would tear it.
 */
void handleScreenshotRoute() {
  constexpr uint16_t kDim = ui::radar::kSize;
  static_assert(kDim % 4 == 0, "BMP rows are padded to 4 bytes; the handler writes unpadded rows");
  const uint8_t* frame = ui::radarFrameBuffer();
  const uint32_t heap_free = ESP.getFreeHeap();
  const uint32_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
  Serial.printf("screenshot: heap free %u, largest block %u\n", static_cast<unsigned>(heap_free),
                static_cast<unsigned>(largest));
  const bmp_writer::Refusal refusal =
      bmp_writer::checkRequest(frame != nullptr, services::ota::checkRunning(), heap_free, largest,
                               config::kScreenshotMinFreeHeap, config::kScreenshotMinLargestBlock);
  if (refusal != bmp_writer::Refusal::None) {
    Serial.printf("screenshot: refused: %s\n", bmp_writer::refusalMessage(refusal));
    s_wm.server->send(503, "text/plain", bmp_writer::refusalMessage(refusal));
    return;
  }

  s_wm.server->setContentLength(bmp_writer::totalSize(kDim, kDim));
  s_wm.server->sendHeader("Cache-Control", "no-store");
  s_wm.server->sendHeader("Content-Disposition", "inline; filename=radar.bmp");
  s_wm.server->send(200, "image/bmp", "");

  ScreenshotSink sink(s_wm.server->client());
  uint8_t header[bmp_writer::kHeaderSize];
  const size_t header_len = bmp_writer::writeHeader(header, sizeof(header), kDim, kDim, config::kDisplayRgbOrder);
  const uint32_t start = millis();
  using bmp_writer::StreamResult;
  StreamResult result = bmp_writer::streamBytes(sink, header, header_len, start, config::kScreenshotDeadlineMs);
  uint16_t row = 0;
  for (; result == StreamResult::Done && row < kDim; ++row) {
    const uint8_t* src = frame + static_cast<size_t>(bmp_writer::sourceRow(row, kDim)) * kDim;
    result = bmp_writer::streamBytes(sink, src, kDim, start, config::kScreenshotDeadlineMs);
  }
  if (result == StreamResult::Done) {
    result = bmp_writer::awaitDrain(sink, start, config::kScreenshotDeadlineMs);
  }
  if (result == StreamResult::Done) {
    Serial.printf("screenshot: sent and acknowledged in %lu ms\n",
                  static_cast<unsigned long>(millis() - start));
  } else {
    Serial.printf("screenshot: transfer %s at row %u after %lu ms\n",
                  result == StreamResult::Timeout ? "timed out" : "failed", static_cast<unsigned>(row),
                  static_cast<unsigned long>(millis() - start));
    tcpAbortConnection(sink.client().fd());  // stop() alone would keep the unsent data queued
    sink.client().stop();
  }
}

void handleRouteGone() { s_wm.server->send(404, "text/plain", "not found"); }

void registerPortalRoutes() {
  s_wm.server->on("/location", HTTP_GET, handleLocationRoute);
  s_wm.server->on("/api/crash-log", HTTP_GET, handleCrashLogRoute);
  s_wm.server->on("/info", HTTP_GET, handleInfoRoute);
  s_wm.server->on("/screenshot.bmp", HTTP_GET, handleScreenshotRoute);
  s_wm.server->on("/reset-wifi", HTTP_POST, handleResetWifiRoute);
  for (const char* uri : {"/update", "/u", "/restart", "/erase", "/exit", "/close"}) {
    s_wm.server->on(uri, handleRouteGone);
  }
}

void ensureWifiManager() {
  if (s_wm_configured) {
    return;
  }
  // Units, range, overlays and coordinates live on their own "Setup" page; the Wi-Fi page
  // shows only network entry.
  s_wm.setParamsPage(true);
  // No Exit button: its /exit route is closed (see handleRouteGone).
  static const char* kPortalMenu[] = {"wifi", "param", "info"};
  s_wm.setMenu(kPortalMenu, 3);
  s_wm.setWebServerCallback(registerPortalRoutes);
  s_wm.setCustomHeadElement(services::portal::kPortalHeadHtml);
  s_wm.setConfigPortalTimeout(config::kWifiPortalTimeoutSec);
  s_wm.setAPStaticIPConfig(IPAddress(192, 168, 4, 1), IPAddress(192, 168, 4, 1),
                           IPAddress(255, 255, 255, 0));
  s_wm.setHostname(config::kPortalHostname);
  s_wm.setAPCallback(onConfigPortalApStarted);
  attachPortalParams(s_wm);
  s_wm_configured = true;
}

void startLanWebPortal() {
  if (!wifiLinkUp() || s_wm.getWebPortalActive() ||
      s_wm.getConfigPortalActive()) {
    return;
  }
  refreshPortalParamValues();
  WiFi.mode(WIFI_STA);
  s_wm.setConfigPortalBlocking(false);
#ifdef WM_MDNS
  MDNS.end();
  if (MDNS.begin(config::kPortalHostname)) {
    MDNS.addService("http", "tcp", 80);
  }
#endif
  s_wm.startWebPortal();
  Serial.printf("LAN config: http://%s.local or http://%s\n",
                config::kPortalHostname, WiFi.localIP().toString().c_str());
}

void stopLanWebPortal() {
  if (!s_wm.getWebPortalActive()) {
    return;
  }
  s_wm.stopWebPortal();
#ifdef WM_MDNS
  MDNS.end();
#endif
}

void prepareSta() {
  WiFi.setTxPower(WIFI_POWER_8_5dBm);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(WIFI_PS_NONE);
  WiFi.setAutoReconnect(true);
}

void startStaConnect(const String& ssid, const String& pass) {
  prepareSta();
  if (ssid.length() > 0) {
    WiFi.begin(ssid.c_str(), pass.c_str());
  } else {
    WiFi.begin();
  }
}

bool waitForLinkWithUi(const char* ssid_for_ui, unsigned long attempt_ms) {
  const unsigned long deadline = millis() + attempt_ms;
  while (millis() < deadline) {
    if (wifiLinkUp()) {
      return true;
    }
    bootButtonPollLongPress();
    statusScreenConnectingTick();
    services::ota::feedLoopWdtIfArmed();  // a pending OTA build arms the loop watchdog; this wait is not a hang
    delay(config::kWifiConnectingFrameMs);
  }
  return wifiLinkUp();
}

bool tryConnectWithUi(const String& ssid, const String& pass, bool show_ui) {
  if (wifiLinkUp()) {
    return true;
  }

  const char* ui_ssid = ssid.length() > 0 ? ssid.c_str() : "network";
  if (show_ui) {
    statusScreenConnectingBegin(ui_ssid);
  }

  for (uint8_t attempt = 1; attempt <= config::kWifiConnectAttempts; ++attempt) {
    if (attempt > 1) {
      Serial.printf("WiFi connect retry %u/%u\n", attempt,
                    config::kWifiConnectAttempts);
      WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
      delay(400);
    }

    startStaConnect(ssid, pass);

    if (waitForLinkWithUi(ui_ssid, config::kWifiConnectAttemptMs)) {
      return true;
    }
  }

  return false;
}

bool connectSavedNetwork(bool show_ui) {
  wifi_mode_t mode = WIFI_MODE_NULL;
  if (esp_wifi_get_mode(&mode) != ESP_OK || mode == WIFI_MODE_NULL) {
    WiFi.mode(WIFI_STA);
    delay(50);
  }

  wifi_config_t conf = {};
  if (esp_wifi_get_config(WIFI_IF_STA, &conf) != ESP_OK) {
    return false;
  }

  if (conf.sta.ssid[0] == '\0') {
    return false;
  }

  // ESP-IDF stores the SSID in a fixed 32-byte field. A maximum-length
  // SSID has no room for a trailing NUL, so copy it to a larger buffer
  // and explicitly terminate it before constructing an Arduino String.
  char ssid_buf[sizeof(conf.sta.ssid) + 1] = {};
  memcpy(ssid_buf, conf.sta.ssid, sizeof(conf.sta.ssid));
  ssid_buf[sizeof(conf.sta.ssid)] = '\0';

  char pass_buf[sizeof(conf.sta.password) + 1] = {};
  memcpy(pass_buf, conf.sta.password, sizeof(conf.sta.password));
  pass_buf[sizeof(conf.sta.password)] = '\0';

  const String ssid(ssid_buf);
  const String pass(pass_buf);

  return tryConnectWithUi(ssid, pass, show_ui);
}

bool openConfigPortal() {
  stopLanWebPortal();
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  delay(50);
  statusScreenPortal();
  s_wm.setConfigPortalBlocking(false);
  s_wm.startConfigPortal(config::kPortalApName);
  while (s_wm.getConfigPortalActive()) {
    bootButtonPollLongPress();
    if (s_wm.process()) {
      return true;
    }
    // After a wrong password the library keeps a stale "connect failed" status, so it reports
    // the next, correct attempt as failed at once even though the link comes up a moment
    // later. The link is what matters: close the portal and carry on.
    if (wifiLinkUp()) {
      s_wm.stopConfigPortal();
      return true;
    }
    delay(10);
  }
  return wifiLinkUp();
}

}  // namespace

bool wifiShowsSetupScreenOnBoot() {
  if (s_force_config_portal) {
    return true;
  }
  Preferences prefs;
  if (!prefs.begin(kWifiPrefsNamespace, true)) {
    return false;
  }
  const bool pending = prefs.getBool(kPrefsForcePortalKey, false);
  prefs.end();
  return pending;
}

void wifiResetCredentialsAndReboot() {
  resetWifiCredentials();
  statusScreenWifiReset();
  delay(800);
  esp_restart();
}

bool wifiReconnect() {
  bootButtonInit();
  Serial.println("WiFi reconnecting...");
  return connectSavedNetwork(true);
}

void wifiLoop() {
  ensureWifiManager();
  if (wifiLinkUp()) {
    if (!s_wm.getWebPortalActive() && !s_wm.getConfigPortalActive()) {
      startLanWebPortal();
    }
    if (s_wm.getWebPortalActive() || s_wm.getConfigPortalActive()) {
      bootButtonPollLongPress();
      s_wm.process();
    }
  } else {
    stopLanWebPortal();
  }
}

bool wifiSetupConnect() {
  bootButtonInit();
  ensureWifiManager();

  const bool force_portal = consumeForceConfigPortal();
  WiFi.setAutoReconnect(false);

  if (force_portal) {
    eraseWifiCredentials();
    WiFi.mode(WIFI_OFF);
    delay(100);
  }

  if (force_portal) {
    Serial.println("Opening WiFi setup portal (after reset)");
    if (openConfigPortal() && wifiLinkUp()) {
      WiFi.setAutoReconnect(true);
      Serial.printf("Connected: %s  IP %s\n", WiFi.SSID().c_str(),
                    WiFi.localIP().toString().c_str());
      return true;
    }
    Serial.println("WiFi connection failed");
    statusScreenConnectFailed();
    return false;
  }

  Serial.println("Connecting to WiFi (portal opens if needed)...");

  if (wifiLinkUp()) {
    WiFi.setAutoReconnect(true);
    Serial.printf("Connected: %s  IP %s\n", WiFi.SSID().c_str(),
                  WiFi.localIP().toString().c_str());
    return true;
  }

  if (storedWifiCredentials() && connectSavedNetwork(true)) {
    WiFi.setAutoReconnect(true);
    Serial.printf("Connected: %s  IP %s\n", WiFi.SSID().c_str(),
                  WiFi.localIP().toString().c_str());
    return true;
  }

  if (storedWifiCredentials()) {
    Serial.println("Saved WiFi could not connect — opening setup portal");
  } else {
    Serial.println("No saved WiFi — opening setup portal");
  }

  if (openConfigPortal() && wifiLinkUp()) {
    WiFi.setAutoReconnect(true);
    Serial.printf("Connected: %s  IP %s\n", WiFi.SSID().c_str(),
                  WiFi.localIP().toString().c_str());
    return true;
  }

  Serial.println("WiFi connection failed");
  statusScreenConnectFailed();
  return false;
}
