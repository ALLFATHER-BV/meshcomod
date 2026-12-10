#include <Arduino.h>   // needed for PlatformIO
#include <Mesh.h>
#include "MyMesh.h"
#if defined(ESP32_PLATFORM) && defined(HAS_TOUCH_UI)
#include <Preferences.h>
#include <esp_system.h>
#include <esp_ota_ops.h>     // recovery-first boot: running slot + reset the boot pointer to factory
#include <esp_partition.h>   // find/erase otadata so the bootloader returns to the recovery
#include <helpers/TouchDiagTrace.h>
#include <helpers/MeshTouchTxTrace.h>
#include <helpers/esp32/TouchPrefsStore.h>   // touchPrefsGetUiRotation for the boot wordmark
#endif
#if defined(ESP32_PLATFORM)
#include <esp_system.h>   // esp_reset_reason() for the boot log (include-guarded; touch pulls it in above too)
#endif

// Believe it or not, this std C function is busted on some platforms!
static uint32_t _atoi(const char* sp) {
  uint32_t n = 0;
  while (*sp && *sp >= '0' && *sp <= '9') {
    n *= 10;
    n += (*sp++ - '0');
  }
  return n;
}

#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  #include <InternalFileSystem.h>
  #if defined(QSPIFLASH)
    #include <CustomLFS_QSPIFlash.h>
    DataStore store(InternalFS, QSPIFlash, rtc_clock);
  #else
  #if defined(EXTRAFS)
    #include <CustomLFS.h>
    CustomLFS ExtraFS(0xD4000, 0x19000, 128);
    DataStore store(InternalFS, ExtraFS, rtc_clock);
  #else
    DataStore store(InternalFS, rtc_clock);
  #endif
  #endif
#elif defined(RP2040_PLATFORM)
  #include <LittleFS.h>
  DataStore store(LittleFS, rtc_clock);
#elif defined(ESP32)
  #include <SPIFFS.h>
  #if defined(HAS_TDECK_GT911)
    #include <SD.h>
    #include <Preferences.h>
    #ifndef PIN_SD_CS
      #define PIN_SD_CS 39      // T-Deck microSD chip-select
    #endif
  #endif
  extern "C" void set_boot_phase(int phase);
  namespace { struct MainBootTrace { MainBootTrace() { set_boot_phase(2); } } _main_boot_trace; }
  DataStore store(SPIFFS, rtc_clock);
  #if defined(WIFI_SSID) || defined(MULTI_TRANSPORT_COMPANION)
    #include "WiFiConfig.h"
  #endif
#endif

// Ethernet-capable board with none of the other exclusive transports selected.
// USB and Ethernet run together through MultiSerialInterface, each registered as its own transport.
// Ordered after BLE_PIN_CODE so the BLE companion envs keep their existing behavior.
#if defined(ESP32) && defined(ETHERNET_ENABLED) && !defined(MULTI_TRANSPORT_COMPANION) \
    && !defined(WIFI_SSID) && !defined(BLE_PIN_CODE)
  #define COMPANION_USB_ETHERNET 1

// The ethernet debug macros print to Serial, which carries the companion protocol here.
// Their output lands mid-frame and a client decodes it as garbage contacts and messages.
// Tested by value, matching SerialEthernetInterface, so an explicit zero stays a valid way to disable it.
#if ETHERNET_DEBUG_LOGGING
  #error "ETHERNET_DEBUG_LOGGING corrupts the USB companion stream, which shares Serial"
#endif

// Reduces a node name to an RFC 1123 label, since a name is free text and a hostname is not.
// Underscore and every other character outside letters and digits becomes a hyphen, and runs collapse.
// A label cannot open or close on a hyphen, so the edges are trimmed and an empty result falls back.
// Output is lowercased by convention, names being case-insensitive, and the caller's buffer caps the 63 octet limit.
// The read is bounded by name_len because node_name can load without a terminator.
// A skipped character does not advance w, so the output bound does not bound the input.
static void toHostLabel(const char* name, size_t name_len, char* out, size_t out_len) {
  if (out == NULL || out_len == 0) return;
  if (name == NULL) name_len = 0;

  size_t w = 0;
  for (size_t r = 0; r < name_len && name[r] && w + 1 < out_len; r++) {
    char c = name[r];
    if (c >= 'A' && c <= 'Z') c += 32;
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
      out[w++] = c;
    } else if (w > 0 && out[w - 1] != '-') {
      out[w++] = '-';
    }
  }
  while (w > 0 && out[w - 1] == '-') w--;
  out[w] = 0;
  if (w == 0) StrHelper::strncpy(out, "meshcore", out_len);
}
#endif

#ifdef ESP32
  #ifdef MULTI_TRANSPORT_COMPANION
    #include <helpers/esp32/MultiTransportCompanionInterface.h>
    MultiTransportCompanionInterface serial_interface;
    #ifndef TCP_PORT
      #define TCP_PORT 5000
    #endif
    #ifndef WS_PORT
      #define WS_PORT 8765
    #endif
  #elif defined(WIFI_SSID)
    #include <helpers/wifi/SerialWifiInterface.h>
    SerialWifiInterface serial_interface;
    #ifndef TCP_PORT
      #define TCP_PORT 5000
    #endif
  #elif defined(BLE_PIN_CODE)
    #include <helpers/esp32/SerialBLEInterface.h>
    SerialBLEInterface serial_interface;
  #elif defined(COMPANION_USB_ETHERNET)
    #include <ESPmDNS.h>
    #include <helpers/MultiSerialInterface.h>
    #include <helpers/ArduinoSerialInterface.h>
    #include <helpers/ethernet/EthernetInterface.h>
    MultiSerialInterface serial_interface;        // fans out to both transports below
    ArduinoSerialInterface usb_serial_interface;  // config / CLI over USB
    ETHERNET_CLASS ethernet_interface;            // CH390: DHCP + companion TCP on ETHERNET_TCP_PORT
  #elif defined(SERIAL_RX)
    #include <helpers/ArduinoSerialInterface.h>
    ArduinoSerialInterface serial_interface;
    HardwareSerial companion_serial(1);
  #else
    #include <helpers/ArduinoSerialInterface.h>
    ArduinoSerialInterface serial_interface;
  #endif
#elif defined(RP2040_PLATFORM)
  //#ifdef WIFI_SSID
  //  #include <helpers/rp2040/SerialWifiInterface.h>
  //  SerialWifiInterface serial_interface;
  //  #ifndef TCP_PORT
  //    #define TCP_PORT 5000
  //  #endif
  // #elif defined(BLE_PIN_CODE)
  //   #include <helpers/rp2040/SerialBLEInterface.h>
  //   SerialBLEInterface serial_interface;
  #if defined(SERIAL_RX)
    #include <helpers/ArduinoSerialInterface.h>
    ArduinoSerialInterface serial_interface;
    HardwareSerial companion_serial(1);
  #else
    #include <helpers/ArduinoSerialInterface.h>
    ArduinoSerialInterface serial_interface;
  #endif
#elif defined(NRF52_PLATFORM)
  #ifdef BLE_PIN_CODE
    #include <helpers/nrf52/SerialBLEInterface.h>
    SerialBLEInterface serial_interface;
  #else
    #include <helpers/ArduinoSerialInterface.h>
    ArduinoSerialInterface serial_interface;
  #endif
#elif defined(STM32_PLATFORM)
  #include <helpers/ArduinoSerialInterface.h>
  ArduinoSerialInterface serial_interface;
#else
  #error "need to define a serial interface"
#endif

/* GLOBAL OBJECTS */
#ifdef DISPLAY_CLASS
  // ui_task itself is defined by the variant target.cpp (1.19); it picks up the
  // serial interface through this hook.
  BaseSerialInterface* companionSerialInterface() { return &serial_interface; }
#endif

StdRNG fast_rng;
SimpleMeshTables tables;
MyMesh the_mesh(radio_driver, fast_rng, rtc_clock, tables, store
   #ifdef DISPLAY_CLASS
      , &ui_task
   #endif
);

/* END GLOBAL OBJECTS */

#if defined(ESP32)
volatile int g_boot_phase = 0;
extern "C" void set_boot_phase(int phase) { g_boot_phase = phase; }
#endif


void halt() {
  while (1) ;
}

/* WIFI RECONNECT TRACKERS */
#if defined(ESP32) && defined(WIFI_SSID)
  bool wifi_needs_reconnect = false;
  unsigned long last_wifi_reconnect_attempt = 0;
#endif

#if defined(ESP32_PLATFORM)
/* Decode the last reset cause for the boot log. Non-touch builds never decoded it, so a
 * spontaneous reboot was indistinguishable from a clean power-up in the serial log. That
 * matters more now that the Wi-Fi watchdog above can restart the node deliberately: without
 * this line there is no way to tell a dead-link reboot from a panic, a brownout or a
 * watchdog, and each implies a different fix. */
static const char* meshcomodResetReasonStr() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:   return "Power-on";
    case ESP_RST_EXT:       return "External pin";
    case ESP_RST_SW:        return "Software (esp_restart)";
    case ESP_RST_PANIC:     return "Panic / exception";
    case ESP_RST_INT_WDT:   return "Interrupt watchdog";
    case ESP_RST_TASK_WDT:  return "Task watchdog";
    case ESP_RST_WDT:       return "Other watchdog";
    case ESP_RST_DEEPSLEEP: return "Deep sleep wake";
    case ESP_RST_BROWNOUT:  return "Brownout";
    case ESP_RST_SDIO:      return "SDIO";
    default:                return "Unknown";
  }
}
#endif

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("[BOOT] setup start");
#if defined(ESP32_PLATFORM)
  Serial.printf("[BOOT] reset reason: %s (%d)\n",
                meshcomodResetReasonStr(), (int)esp_reset_reason());
#endif

#if defined(ESP32_PLATFORM) && defined(HAS_TOUCH_UI)
  // Record which slot we booted from so the recovery's "Boot firmware" can return
  // here. Recovery-first itself is enforced by the CUSTOM bootloader (it boots
  // factory by default and an ota slot only on its one-shot flag), so we must NOT
  // touch otadata here — otadata just tracks which A/B slot is current, and the
  // bootloader's default-to-factory is what makes recovery survive ANY app
  // (Meshtastic included). Skipped where there's no factory partition (V4 /
  // standalone dual-OTA T-Deck).
  {
    const esp_partition_t* fac =
        esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    if (fac) {
      const esp_partition_t* run = esp_ota_get_running_partition();
      Preferences pslot;
      if (pslot.begin("mcboot", false)) {
        pslot.putString("slot", (run && run->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1) ? "ota_1" : "ota_0");
        pslot.end();
      }
    }
  }
#endif
  {
    bool aes_ok = mesh::Utils::selfTestAES();
    Serial.printf("[BOOT] AES self-test: %s\n", aes_ok ? "PASS" : "FAIL");
  #if defined(ESP32_PLATFORM) && defined(HAS_TOUCH_UI)
    mesh_touch_tx_tracef("AES_SELFTEST: %s", aes_ok ? "PASS" : "FAIL");
  #endif
  }

  board.begin();
  Serial.println("[BOOT] board ok");

#ifdef DISPLAY_CLASS
  DisplayDriver* disp = NULL;
  if (display.begin()) {
    disp = &display;
#if defined(ESP32_PLATFORM) && defined(HAS_TOUCH_UI)
    // Rotate the panel to the saved UI orientation BEFORE painting the boot
    // wordmark, so it's upright in landscape too (UITask applies the same
    // hardware rotation later for the LVGL UI). ROT_90->1, ROT_270->3.
    {
      uint8_t r = touchPrefsGetUiRotation();
      if (r == 1)      display.setDisplayRotation(1);
      else if (r == 3) display.setDisplayRotation(3);
    }
#endif
    disp->startFrame();
    // Centered MESHCOMOD title so the pre-LVGL boot window looks like the
    // product, not a debug screen. Size 2 fits comfortably in 240 px (size 3
    // wraps the trailing "D" because the Adafruit GFX font has no kerning).
    disp->setTextSize(2);
    disp->drawTextCentered(disp->width() / 2, disp->height() / 2 - 8, "MESHCOMOD");
    disp->endFrame();
  }
#endif

  if (!radio_init()) { halt(); }
  Serial.println("[BOOT] radio ok");

  fast_rng.begin(radio_driver.getRngSeed());

#if defined(ESP32_PLATFORM) && defined(HAS_TOUCH_UI)
  {
    Preferences prefs;
    if (prefs.begin("mcboot", false)) {
      uint32_t bn = prefs.getUInt("n", 0);
      ++bn;
      prefs.putUInt("n", bn);
      prefs.end();
      meshcomod_touch_set_boot_stats(bn, static_cast<uint8_t>(esp_reset_reason()));
      Serial.printf("[BOOT] touch_boot_n=%lu reason=%u\n",
                    static_cast<unsigned long>(bn),
                    static_cast<unsigned>(esp_reset_reason()));
    }
    the_mesh.initTxtTxUniquenessFromRng();
  }
#endif

#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  InternalFS.begin();
  #if defined(QSPIFLASH)
    if (!QSPIFlash.begin()) {
      // debug output might not be available at this point, might be too early. maybe should fall back to InternalFS here?
      MESH_DEBUG_PRINTLN("CustomLFS_QSPIFlash: failed to initialize");
    } else {
      MESH_DEBUG_PRINTLN("CustomLFS_QSPIFlash: initialized successfully");
    }
  #else
  #if defined(EXTRAFS)
      ExtraFS.begin();
  #endif
  #endif
  store.begin();
  the_mesh.begin(
    #ifdef DISPLAY_CLASS
        disp != NULL
    #else
        false
    #endif
  );

#ifdef BLE_PIN_CODE
  serial_interface.begin(BLE_NAME_PREFIX, the_mesh.getNodePrefs()->node_name, the_mesh.getBLEPin());
#else
  serial_interface.begin(Serial);
#endif
  the_mesh.startInterface(serial_interface);
#elif defined(RP2040_PLATFORM)
  LittleFS.begin();
  store.begin();
  the_mesh.begin(
    #ifdef DISPLAY_CLASS
        disp != NULL
    #else
        false
    #endif
  );

  //#ifdef WIFI_SSID
  //  WiFi.begin(WIFI_SSID, WIFI_PWD);
  //  serial_interface.begin(TCP_PORT);
  // #elif defined(BLE_PIN_CODE)
  //   char dev_name[32+16];
  //   sprintf(dev_name, "%s%s", BLE_NAME_PREFIX, the_mesh.getNodeName());
  //   serial_interface.begin(dev_name, the_mesh.getBLEPin());
  #if defined(SERIAL_RX)
    companion_serial.setPins(SERIAL_RX, SERIAL_TX);
    companion_serial.begin(115200);
    serial_interface.begin(companion_serial);
  #else
    serial_interface.begin(Serial);
  #endif
    the_mesh.startInterface(serial_interface);
#elif defined(ESP32)
  // Storage selection. SPIFFS by default; use the SD card under /meshcomod when
  // SPIFFS is unavailable (e.g. installed under Launcher) OR the user opted in
  // ("Store data on SD"). The SD shares the LoRa SPI bus, already brought up by
  // radio_init() above, so SD.begin's spi.begin is a no-op. Graceful: any SD
  // failure falls back to SPIFFS so the device always boots.
  bool spiffs_ok = SPIFFS.begin(false);   // try first WITHOUT auto-format
  bool sd_storage = false;
#if defined(HAS_TDECK_GT911)
  {
    extern SPIClass* tdeckSharedSPI();
    bool use_sd_pref = false, setup_done = false;
    { Preferences _p; if (_p.begin("touch", true)) {
        use_sd_pref = _p.getBool("use_sd", false);    // explicit user choice
        setup_done  = _p.getBool("setup_ok", false);  // finished first-run setup
        _p.end();
    } }

    // First-run SD default: the very first time meshcomod boots on a brand-new
    // device — the user hasn't finished setup yet AND nothing is stored on
    // SPIFFS — prefer the SD card when one is present. Keeps internal flash free
    // and is Launcher-friendly. The "no SPIFFS data" guard is what makes this
    // safe: a device that already holds data on internal flash (e.g. one updated
    // from an earlier build) is never silently migrated onto an empty card.
    bool spiffs_has_data = spiffs_ok &&
        (SPIFFS.exists("/new_prefs") || SPIFFS.exists("/node_prefs") ||
         SPIFFS.exists("/identity/_main.id"));
    bool fresh_install = !use_sd_pref && !setup_done && !spiffs_has_data;

    bool want_sd = !spiffs_ok      // no usable SPIFFS partition -> must use SD
                || use_sd_pref     // user opted in
                || fresh_install;  // brand-new device: try SD first
    SPIClass* _spi = tdeckSharedSPI();
    if (want_sd && _spi) {
      for (int a = 0; a < 4 && !sd_storage; ++a) {   // short mount ladder (cold cards)
        SD.end();
        delay(a == 0 ? 40 : 220);
        if (SD.begin(PIN_SD_CS, *_spi, 4000000, "/sd", 3) && SD.cardType() != CARD_NONE) {
          sd_storage = store.useSdStorage();
        }
      }
      // On a genuine first run, persist the auto-pick so the "Store data on SD"
      // toggle reflects it and the choice sticks on every later boot.
      if (fresh_install && sd_storage && !use_sd_pref) {
        Preferences _p; if (_p.begin("touch", false)) { _p.putBool("use_sd", true); _p.end(); }
        Serial.println("[BOOT] first run + SD card present -> data defaults to SD");
      }
    }
  }
#endif
  if (!sd_storage && !spiffs_ok) SPIFFS.begin(true);   // last resort: format SPIFFS
  Serial.printf("[BOOT] storage: %s\n", sd_storage ? "SD /meshcomod" : "SPIFFS");
  store.begin();
  the_mesh.begin(
    #ifdef DISPLAY_CLASS
        disp != NULL
    #else
        false
    #endif
  );
  Serial.println("[BOOT] mesh ok");

#if defined(WIFI_SSID) || defined(MULTI_TRANSPORT_COMPANION)
  wifiConfigBegin();
  Serial.println("[BOOT] wifiConfig ok");
#endif

#ifdef MULTI_TRANSPORT_COMPANION
  board.setInhibitSleep(true);
  serial_interface.begin(Serial, TCP_PORT, WS_PORT);
  Serial.println("[BOOT] serial_interface ok");
  serial_interface.setBroadcastResponses(true);  // RX log, channel messages, etc. go to all clients (USB + TCP + WS [+ BLE]), not only last sender
  /* Pick BLE vs WiFi at boot. The ESP32-S3 doesn't have enough internal heap
   * (esp_wifi_init needs ~50KB for DMA buffers) to run Bluedroid BLE +
   * LVGL/TFT + WiFi all at once — esp_wifi_init silently returns ESP_ERR_NO_MEM,
   * leaving WiFi.getMode() at WIFI_MODE_NULL. So we mutex them: if the user
   * has saved WiFi credentials AND the radio is enabled, skip BLE init and
   * use WiFi exclusively. Otherwise init BLE. Toggle by saving/clearing creds
   * + reboot (saveWifiCb auto-restarts). On the touch build the user can also
   * pick Wi-Fi with no creds yet (to scan/configure on-device) — wantsWifi()
   * returns true for that case so the radio comes up scannable. */
  bool want_wifi = wifiConfigWantsWifi();
  /* Wi-Fi + BLE now COEXIST (NimBLE host is light enough — the old Bluedroid
   * heap clash is gone). Bring Wi-Fi up FIRST: esp_wifi_init grabs a big
   * contiguous DMA block, so let it claim memory before BLE. (Association
   * happens later in loop(); this just inits the stack.) */
  if (want_wifi) {
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(false);
    WiFi.persistent(false);
  }
#if defined(BLE_PIN_CODE)
  /* Always stash the BLE params so the toggle can bring BLE up live later, even
   * if we defer it now. Then co-init BLE if the user has it enabled AND there's
   * comfortable internal heap left after Wi-Fi — otherwise defer to Wi-Fi-only
   * this boot rather than risk an OOM at NimBLE init (recoverable via the live
   * toggle once memory frees). */
  // Defensive: force node_name NUL-terminated before it builds the BLE device
  // name. Under Launcher (degraded storage) it can load non-terminated, which
  // is what overran the BLE name buffer; the snprintf there now bounds the write,
  // and this bounds the read so the name is the first <=31 chars, not garbage.
  { NodePrefs* _np = the_mesh.getNodePrefs();
    _np->node_name[sizeof(_np->node_name) - 1] = '\0'; }
  serial_interface.prepareBle(BLE_NAME_PREFIX, the_mesh.getNodePrefs()->node_name, the_mesh.getBLEPin());
  if (wifiConfigGetBleEnabled()) {
#if defined(HAS_TOUCH_UI)
    /* Touch (LVGL) builds only: the LVGL + TFT framebuffers already hold a big
     * chunk of internal RAM, so co-initing the NimBLE controller on top of
     * Wi-Fi can OOM. Gate BLE on comfortable free heap; if low, defer it and
     * let the live toggle bring it up once memory frees. */
    const size_t BLE_COEXIST_MIN_FREE  = 50 * 1024;   // free heap after Wi-Fi to also start BLE
    const size_t BLE_COEXIST_MIN_BLOCK = 20 * 1024;   // largest contiguous block (NimBLE controller/host)
    const size_t freeh  = ESP.getFreeHeap();
    const size_t maxblk = ESP.getMaxAllocHeap();
    if (!want_wifi || (freeh >= BLE_COEXIST_MIN_FREE && maxblk >= BLE_COEXIST_MIN_BLOCK)) {
      serial_interface.beginBle(BLE_NAME_PREFIX, the_mesh.getNodePrefs()->node_name, the_mesh.getBLEPin());
      Serial.printf("[boot] BLE co-init OK (wifi=%d free=%u maxblk=%u)\n", (int)want_wifi, (unsigned)freeh, (unsigned)maxblk);
    } else {
      Serial.printf("[boot] BLE deferred: low heap (free=%u maxblk=%u) — toggle to retry\n", (unsigned)freeh, (unsigned)maxblk);
    }
#else
    /* OLED / e-ink multi-transport companion (no LVGL framebuffers): NimBLE and
     * Wi-Fi coexist with plenty of internal-RAM headroom here, so co-init BLE
     * at boot unconditionally — same as v1.15.x. Applying the touch heap-defer
     * gate to these boards regressed BLE once Wi-Fi credentials were set: BLE
     * got deferred at boot, and the runtime long-press toggle couldn't bring
     * the BT controller up after Wi-Fi had already claimed memory, so BLE
     * silently stayed off while the UI reported it enabled (issue #32). */
    (void)want_wifi;
    serial_interface.beginBle(BLE_NAME_PREFIX, the_mesh.getNodePrefs()->node_name, the_mesh.getBLEPin());
    Serial.printf("[boot] BLE co-init (wifi=%d free=%u)\n", (int)want_wifi, (unsigned)ESP.getFreeHeap());
#endif
  }
#endif
#elif defined(WIFI_SSID)
  board.setInhibitSleep(true);   // prevent sleep when WiFi is active
  WiFi.setAutoReconnect(true);

  WiFi.onEvent([](WiFiEvent_t event, WiFiEventInfo_t info){
      if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
          WIFI_DEBUG_PRINTLN("WiFi disconnected. Flagging for reconnect...");
          wifi_needs_reconnect = true;
      } else if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
          WIFI_DEBUG_PRINTLN("WiFi connected successfully!");
          wifi_needs_reconnect = false;
      }
  });

  if (wifiConfigHasRuntime()) {
    char ssid[WIFI_CONFIG_SSID_MAX];
    char pwd[WIFI_CONFIG_PWD_MAX];
    wifiConfigGetSsid(ssid, sizeof(ssid));
    wifiConfigGetPwd(pwd, sizeof(pwd));
    WiFi.begin(ssid, pwd[0] ? pwd : nullptr);
  } else {
    WiFi.begin(WIFI_SSID, WIFI_PWD);
  }
  serial_interface.begin(TCP_PORT);
#elif defined(COMPANION_USB_ETHERNET)
  usb_serial_interface.begin(Serial);
  serial_interface.addInterface(InterfaceType::USB, &usb_serial_interface);
  // A failed begin() means the controller is missing or miswired rather than the cable being unplugged.
  if (ethernet_interface.begin()) {
    // A DHCP lease carrying the node name gives a stable name to reach the device by.
    // Without it the server invents one from the MAC, which can hold a space and resolve nowhere.
    char hostname[33];
    NodePrefs* np = the_mesh.getNodePrefs();
    toHostLabel(np->node_name, sizeof(np->node_name), hostname, sizeof(hostname));
    bool host_ok = ethernet_interface.setHostname(hostname);
    // A DHCP hostname only resolves where the server registers it in DNS, which many do not.
    // An mDNS responder answers for the same label as <name>.local regardless of the server.
    // The responder starts before the lease arrives and answers once the interface holds an address.
    bool mdns_ok = MDNS.begin(hostname);
    if (mdns_ok) MDNS.addService("meshcore", "tcp", ETHERNET_TCP_PORT);
    serial_interface.addInterface(InterfaceType::Ethernet, &ethernet_interface);
    // Both results are reported because a silent failure here looks identical to a server that did not register the name.
    Serial.printf("[BOOT] usb+ethernet ok, hostname '%s' dhcp=%s mdns=%s\n",
                  hostname, host_ok ? "ok" : "FAILED", mdns_ok ? "ok" : "FAILED");
  } else {
    Serial.println("[BOOT] ethernet FAILED (CH390 init) - USB only");
  }
#elif defined(BLE_PIN_CODE)
  serial_interface.begin(BLE_NAME_PREFIX, the_mesh.getNodePrefs()->node_name, the_mesh.getBLEPin());
#elif defined(SERIAL_RX)
  companion_serial.setPins(SERIAL_RX, SERIAL_TX);
  companion_serial.begin(115200);
  serial_interface.begin(companion_serial);
#else
  serial_interface.begin(Serial);
#endif
  the_mesh.startInterface(serial_interface);
#else
  #error "need to define filesystem"
#endif

  sensors.begin();
  // sensors.begin() always leaves GPS off after its boot-time detection probe
  // (see EnvironmentSensorManager::begin()) - restore the user's own saved
  // preference here instead of leaving it a dead flag that never takes
  // effect until manually re-set every single reboot.
  if (the_mesh.getNodePrefs()->gps_enabled) {
    sensors.setSettingValue("gps", "1");
  }

#ifdef DISPLAY_CLASS
  ui_task.begin(disp, &sensors, the_mesh.getNodePrefs());  // still want to pass this in as dependency, as prefs might be moved
#endif

  board.onBootComplete();
}

void loop() {
  // Run UI first every iteration so splash can dismiss at 3s even if mesh/serial blocks later (was stuck on version screen when the_mesh.loop() ran before ui_task.loop()).
#ifdef DISPLAY_CLASS
  ui_task.loop();
#endif
#ifdef MULTI_TRANSPORT_COMPANION
  static bool wifi_started = false;
  static uint32_t last_wifi_retry_ms = 0;
  static const uint32_t WIFI_RETRY_INTERVAL_MS = 10000;
  // How long a station may stay associated with no address before we force a clean
  // re-association. Longer than a normal DHCP exchange, short enough to self-heal fast.
  static const uint32_t WIFI_NO_IP_GRACE_MS = 20000;
  // After this many consecutive failed recovery attempts, stop retrying the same way and
  // tear the radio all the way down before re-initialising it.
  static const uint8_t  WIFI_RECOVERY_ESCALATE_AFTER = 3;
  // Last resort for an unattended node: reboot if the link has been unusable this long
  // despite every retry and escalation. Generous enough that a slow AP reboot or a DHCP
  // server restart resolves on its own well before we bounce.
  static const uint32_t WIFI_DEAD_REBOOT_MS = 15UL * 60UL * 1000UL;
  static uint32_t wifi_down_since_ms = 0;   // first moment the link stopped being usable
  static uint8_t  wifi_retry_count = 0;     // consecutive failed recovery attempts
  /* Only reboot for a link that WORKED and then died — that is the wedge this targets.
   * A companion carried out of range of its AP never associates, and rebooting cannot
   * conjure an access point; without this it would bounce every WIFI_DEAD_REBOOT_MS for
   * as long as it is away from home, dropping BLE and USB sessions each time. A node that
   * boots while its AP is still down is covered by the retry and escalation above. */
  static bool     wifi_was_ever_usable = false;
  static bool wifi_radio_prev = true;
  static bool wifi_radio_inited = false;
  /* BLE-vs-WiFi mutex (chosen at setup based on saved creds + radio_en pref):
   * if BLE was initialized, do NOT attempt to bring WiFi up here — esp_wifi_init
   * would fail with ESP_ERR_NO_MEM after Bluedroid grabbed the internal heap,
   * and the resulting OOM cascade freezes LVGL. Only run the WiFi state
   * machine if creds are saved AND the radio pref is on, mirroring `want_wifi`
   * in setup(). (Touch may also want Wi-Fi up with no creds, to scan.) */
  bool wifi_radio_en = wifiConfigWantsWifi();
  if (!wifi_radio_inited) {
    wifi_radio_inited = true;
    wifi_radio_prev = wifi_radio_en;
  } else if (wifi_radio_en != wifi_radio_prev) {
    wifi_radio_prev = wifi_radio_en;
    if (!wifi_radio_en) {
      WiFi.disconnect(true);
      delay(50);
      WiFi.mode(WIFI_OFF);
      /* Same hazard as the escalation path: WIFI_OFF invalidates the listener
       * sockets, and startTcpServer() would no-op on the stale _tcp_started flag
       * when the user turns the radio back on. */
      serial_interface.stopTcpServer();
      serial_interface.enableTcp();
    }
    wifi_started = false;
    // Deliberate downtime is not a dead link. Clear the counters so re-enabling the radio
    // does not immediately trip the dead-link reboot on a stale timestamp.
    wifi_down_since_ms = 0;
    wifi_retry_count = 0;
    wifi_was_ever_usable = false;
  }
  /* UI may have changed SSID/PWD and asked for a re-apply. Trigger re-begin
   * by forcing wifi_started=false; on next iter the block below will WiFi.begin
   * with the freshly-saved credentials. Also handles toggling radio_en off
   * from the UI (the transition above already covered the on case). */
  if (wifiConfigConsumeApplyRequest()) {
    /* Only touch WiFi state if it was actually started this session. When
     * BLE is the active transport (no creds saved), WiFi was never inited
     * and calling WiFi.disconnect()/mode(WIFI_OFF) would trigger esp_wifi_init
     * under low heap → crash. Setting wifi_started=false here is harmless;
     * setup() will re-pick BLE-vs-WiFi on the auto-reboot from saveWifiCb. */
    if (wifi_started) {
      if (!wifi_radio_en) {
        WiFi.disconnect(true);
        delay(50);
        WiFi.mode(WIFI_OFF);
      } else {
        WiFi.disconnect(false, false);
        delay(50);
      }
    }
    wifi_started = false;
    last_wifi_retry_ms = 0;
    // Credentials just changed; any prior failures relate to the old ones.
    wifi_down_since_ms = 0;
    wifi_retry_count = 0;
    wifi_was_ever_usable = false;
  }
  if (wifi_radio_en) {
    if (!wifi_started) {
      wifi_started = true;
      WiFi.mode(WIFI_STA);
      /* DO NOT call WiFi.setSleep(false) here. Modem power save is a plausible contributor
       * to missed DHCP renewals (the station keeps reporting WL_CONNECTED while its address
       * silently goes to 0.0.0.0), but this is a multi-transport build: NimBLE co-inits with
       * Wi-Fi, and esp_wifi aborts at runtime when modem sleep is disabled while Bluetooth is
       * enabled ("Should enable WiFi modem sleep when both WiFi and Bluetooth are enabled").
       * That turns a rare drop into a guaranteed boot loop. Tried, panicked, reverted.
       * If modem sleep ever needs disabling, BLE must be off for the whole session. */
      if (wifiConfigHasRuntime()) {
        char ssid[WIFI_CONFIG_SSID_MAX];
        char pwd[WIFI_CONFIG_PWD_MAX];
        wifiConfigGetSsid(ssid, sizeof(ssid));
        wifiConfigGetPwd(pwd, sizeof(pwd));
        if (strlen(ssid) > 0) {
          WiFi.begin(ssid, pwd[0] ? pwd : nullptr);
          last_wifi_retry_ms = millis();
        }
      }
    }
    // Automatic WiFi recovery for TCP mode: retry connection periodically if link drops.
    //
    // A station can stay associated (WL_CONNECTED) while holding no address: a DHCP lease
    // that expires without a successful renewal leaves localIP() at 0.0.0.0 while status()
    // still reports connected. Every TCP/WebSocket listener is then unreachable and the
    // association-only check below never fires, so the node sits there until rebooted.
    // Track how long we have been associated without an address and force a clean
    // re-association past WIFI_NO_IP_GRACE_MS. The grace period avoids tearing down a link
    // that is merely still completing its initial DHCP exchange.
    static uint32_t assoc_no_ip_since_ms = 0;
    bool wifi_assoc = (WiFi.status() == WL_CONNECTED);
    bool wifi_has_ip = false;
    if (wifi_assoc) {
      IPAddress ip = WiFi.localIP();
      wifi_has_ip = !(ip[0] == 0 && ip[1] == 0 && ip[2] == 0 && ip[3] == 0);
    }
    if (!wifi_assoc || wifi_has_ip) {
      assoc_no_ip_since_ms = 0;
    } else if (assoc_no_ip_since_ms == 0) {
      assoc_no_ip_since_ms = millis();
    }
    bool wifi_stuck_no_ip = (assoc_no_ip_since_ms != 0) &&
        ((uint32_t)(millis() - assoc_no_ip_since_ms) >= WIFI_NO_IP_GRACE_MS);
    /* A link only counts as usable once it holds an address. Track how long it has been
     * unusable so an unattended node can escalate its recovery and, failing that, reboot
     * itself rather than sit dead until someone walks over to it. */
    if (wifi_assoc && wifi_has_ip) {
      wifi_was_ever_usable = true;
      if (wifi_down_since_ms != 0) {
        Serial.printf("[wifi] link restored after %lus, %u retries\n",
                      (unsigned long)((millis() - wifi_down_since_ms) / 1000),
                      (unsigned)wifi_retry_count);
      }
      wifi_down_since_ms = 0;
      wifi_retry_count = 0;
    } else if (wifi_down_since_ms == 0) {
      wifi_down_since_ms = millis();
    }
    if (wifiConfigHasRuntime() && (!wifi_assoc || wifi_stuck_no_ip)) {
      uint32_t now = millis();
      if ((uint32_t)(now - last_wifi_retry_ms) >= WIFI_RETRY_INTERVAL_MS) {
        last_wifi_retry_ms = now;
        if (wifi_retry_count < 255) wifi_retry_count++;
        char ssid[WIFI_CONFIG_SSID_MAX];
        char pwd[WIFI_CONFIG_PWD_MAX];
        wifiConfigGetSsid(ssid, sizeof(ssid));
        wifiConfigGetPwd(pwd, sizeof(pwd));
        if (strlen(ssid) > 0) {
          if (wifi_stuck_no_ip) {
            // Associated but address-less: drop the association so the next begin()
            // runs a fresh DHCP exchange instead of resuming the dead lease.
            WiFi.disconnect();
            assoc_no_ip_since_ms = 0;
          }
          /* Escalation: a plain disconnect+begin cannot recover a driver that has wedged
           * deeper (auth loop, stale AP record, an interface the SDK still believes is up).
           * Every WIFI_RECOVERY_ESCALATE_AFTER failed cycles, tear the radio all the way
           * down and re-init it before trying again. */
          if ((wifi_retry_count % WIFI_RECOVERY_ESCALATE_AFTER) == 0) {
            Serial.printf("[wifi] escalating: full radio re-init after %u failed retries\n",
                          (unsigned)wifi_retry_count);
            WiFi.disconnect(true, false);
            delay(100);
            WiFi.mode(WIFI_OFF);
            delay(200);
            WiFi.mode(WIFI_STA);
            delay(100);
            /* WIFI_OFF destroys the netif, which invalidates the sockets the TCP and
             * WebSocket listeners are bound to. They were started once in setup(), and
             * startTcpServer() is idempotent on _tcp_started, so without clearing that
             * flag it no-ops forever and the companion link stays dead while the node
             * itself runs on happily. stopTcpServer() also clears _tcp_enabled, so
             * re-enable it and let the existing per-loop startTcpServer() re-arm once
             * the link is back. */
            serial_interface.stopTcpServer();
            serial_interface.enableTcp();
          }
          WiFi.begin(ssid, pwd[0] ? pwd : nullptr);
        }
      }
    }
    /* Last resort. Everything above has had WIFI_DEAD_REBOOT_MS to bring the link back.
     * A reboot is the only remaining lever, and for an unattended node an automatic one
     * beats staying dark until someone is physically present. Gated on runtime credentials
     * for the same reason the retry above is: with none there is no recovery path to have
     * failed, so rebooting on a loop would be worse than sitting idle. */
    if (wifiConfigHasRuntime() && wifi_was_ever_usable && wifi_down_since_ms != 0 &&
        (uint32_t)(millis() - wifi_down_since_ms) >= WIFI_DEAD_REBOOT_MS) {
      Serial.printf("[wifi] link unusable for %lus after %u retries, rebooting\n",
                    (unsigned long)((millis() - wifi_down_since_ms) / 1000),
                    (unsigned)wifi_retry_count);
      /* Flush pending contact writes first. Contact updates are rate-capped behind
       * dirty_contacts_expiry to spare the flash, so a bare restart drops whatever has
       * not been written yet — the same data loss the CMD_REBOOT handler avoids by
       * saving before it reboots. A deliberate reboot must not cost the user contacts.
       * board.reboot() rather than ESP.restart() to match every other reset path here. */
      the_mesh.uiPersistContacts();
      Serial.flush();
      delay(200);
      board.reboot();
    }
    /* SNTP: kick off when Wi-Fi associates; once system time syncs, push it
     * into the mesh RTC so timestamps on messages are accurate. */
    static bool sntp_kicked = false;
    static bool sntp_pushed = false;
    static uint32_t sntp_kick_ms = 0;
    if (WiFi.status() == WL_CONNECTED) {
      if (!sntp_kicked) {
        /* Brussels timezone with DST rules baked in (POSIX "CET-1CEST,...").
         * On touch builds the base is shifted by the user's manual hour offset
         * (Settings -> Device -> Time offset) so localtime() matches what they
         * set. configTzTime only affects localtime() display; the mesh RTC
         * still stores UTC seconds (protocol-facing). */
        char _tz[48];
#if defined(HAS_TOUCH_UI)
        touchPrefsBuildLocalTz(_tz, sizeof _tz);
#else
        strncpy(_tz, "CET-1CEST,M3.5.0,M10.5.0/3", sizeof _tz);
        _tz[sizeof _tz - 1] = '\0';
#endif
        configTzTime(_tz, "pool.ntp.org", "time.google.com");
        sntp_kicked = true;
        sntp_kick_ms = millis();
      } else if (!sntp_pushed && (uint32_t)(millis() - sntp_kick_ms) >= 1500) {
        time_t t = time(nullptr);
        if (t > 1700000000) {
          /* Mesh RTC stores UTC seconds (protocol-facing); display layer
           * converts to local via localtime_r() using the TZ from configTzTime. */
          rtc_clock.setCurrentTime((uint32_t)t);
          sntp_pushed = true;
        }
      }
    } else {
      // Link dropped: allow re-sync on next reconnect.
      if (sntp_kicked && !sntp_pushed) sntp_kicked = false;
    }
  }
  // Defer TCP and WebSocket until after splash dismisses so the_mesh.loop() never blocks on accept() before ui_task.loop() runs.
  static const uint32_t TCP_DEFER_MS = 5000;   // 5 s: don't start TCP/WS until version screen has dismissed
  /* Only start TCP / WS when WiFi was actually brought up. In BLE-only mode
   * (no saved creds) the lwIP stack is never initialized — calling
   * WiFiServer::begin() crashes with a tcpip_adapter assert. */
  if (millis() > TCP_DEFER_MS && wifi_started) {
    serial_interface.startTcpServer(WiFi.status() == WL_CONNECTED);
    serial_interface.tickWebSocketHandshake();
  }
#endif
  the_mesh.loop();
#ifdef COMPANION_USB_ETHERNET
  // Nothing else drives BaseSerialInterface::loop(), which the Ethernet transport needs to accept clients.
  serial_interface.loop();
#endif
  sensors.loop();
  rtc_clock.tick();
  // Variant hook from 1.18. A no-op for the boards meshcomod ships, but several boards in
  // the tree override it (solar, trackers, M1, T1000-E), and upstream's own loop calls it.
  board.loop();

  // (1.16) sleep when there's no pending work — nRF power saving
  if (!the_mesh.hasPendingWork()) {
#if defined(NRF52_PLATFORM)
    board.sleep(0); // nrf ignores seconds param, sleeps whenever possible
#endif
  }

  // (1.16) non-blocking WiFi auto-reconnect (event-flagged in setup). Touch /
  // multi-transport builds run their own WiFi reconnect state machine above and
  // don't include SerialWifiInterface's WIFI_DEBUG_PRINTLN, so skip it there.
#if defined(ESP32) && defined(WIFI_SSID) && !defined(MULTI_TRANSPORT_COMPANION)
  if (wifi_needs_reconnect && (millis() - last_wifi_reconnect_attempt > 10000)) {
    WIFI_DEBUG_PRINTLN("Attempting manual WiFi reconnect...");
    WiFi.disconnect();
    WiFi.reconnect();
    last_wifi_reconnect_attempt = millis();
  }
#endif

  // (fork) drive the in-firmware OTA staged-reboot
#if defined(ESP32_PLATFORM)
  board.pollHttpOtaReboot();
#endif
}
