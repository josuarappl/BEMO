// ===========================================================================
//  BEMO-Bruecke
//  Seeed XIAO ESP32-S3 als Matter-Controller fuer einen Saugroboter (getestet: Dreame X40 Ultra)
//
//  - koppelt sich per Matter mit dem Roboter (die Hersteller-App bleibt nutzbar)
//  - abonniert RVC Operational State, RVC Run Mode, RVC Clean Mode (und Power Source, falls vorhanden)
//  - schickt jede Sekunde eine Zeile per UART an die Augen (D6 = GPIO43 und D7 = GPIO44, 115200 Baud):
//        "<zustand> <akku> <online> <reinigung> <fehlergruppe>\n"
//        z. B. "docked -1 1 vacuum_mop -"   oder ohne Roboter "unknown -1 0 - -"
//
//  Konsole ueber USB (115200 Baud), Zeilenende CR oder CR+LF:
//    matter esp wifi connect <ssid> <passwort>   WLAN speichern
//    matter esp bemo pair <code>                 koppeln (Matter-Code aus der Roboter-App)
//    matter esp bemo pair-ip <ip> <code>         koppeln mit fester IP (wenn die Suche nichts findet)
//    matter esp bemo suche                       koppelbare Geraete im Netz anzeigen
//    matter esp bemo stop                        laufendes Koppeln / Suche abbrechen
//    matter esp bemo status                      WLAN, Abo und aktuelle Zeile
//    matter esp bemo unpair                      Kopplung beim Roboter entfernen
//    matter esp bemo scan                        WLANs in Reichweite
//    matter esp bemo wlan                        gespeichertes WLAN und Signal
//
//  ESP-IDF 5.4.1, esp-matter release/v1.4.2 (Beispiel "controller" als Grundlage)
// ===========================================================================

#include <esp_err.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <esp_netif.h>
#include <esp_event.h>
#include <nvs_flash.h>
#include <driver/uart.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include <esp_matter.h>
#include <esp_matter_console.h>
#include <esp_matter_controller_client.h>
#include <esp_matter_controller_console.h>
#include <esp_matter_controller_pairing_command.h>
#include <esp_matter_controller_subscribe_command.h>
#include <esp_matter_controller_utils.h>
#include <common_macros.h>

#include <app-common/zap-generated/ids/Attributes.h>
#include <app-common/zap-generated/ids/Clusters.h>
#include <credentials/attestation_verifier/DeviceAttestationVerifier.h>
#include <lib/core/TLV.h>
#include <platform/CHIPDeviceLayer.h>
#include <setup_payload/ManualSetupPayloadParser.h>
#include <setup_payload/SetupPayload.h>

static const char *TAG = "bemo";
#define BEMO_VERSION "25.11."

using namespace chip;
using namespace chip::app::Clusters;

// ---------------------------------------------------------------------------
//  Einstellungen
// ---------------------------------------------------------------------------
static const NodeId   ROBOT_NODE_ID   = 0x5A;       // NodeId, die der Roboter beim Koppeln bekommt
static const uint64_t CTRL_NODE_ID    = 112233;     // eigene NodeId (wie im esp-matter-Beispiel)
static const uint64_t CTRL_FABRIC_ID  = 1;
static const uint16_t CTRL_LISTEN     = 5580;
static const uint16_t SUB_MIN_S       = 0;          // Abo: Berichte sofort
static const uint16_t SUB_MAX_S       = 60;         // Abo: spaetestens alle 60 s ein Lebenszeichen
static const int      UART_TX_D6      = 43;
static const int      UART_TX_D7      = 44;
static const int      UART_BAUD       = 115200;

// ---------------------------------------------------------------------------
//  Zustand des Roboters (Matter-Task schreibt, UART-Task liest)
// ---------------------------------------------------------------------------
struct Mode { uint8_t mode; char label[32]; uint16_t tags[4]; uint8_t ntags; };

struct RobotStatus {
    int  opState    = -1;        // RvcOperationalState.OperationalState, -1 = unbekannt
    int  errorId    = 0;         // ErrorStateID
    int  runMode    = -1;
    int  cleanMode  = -1;
    int  battery    = -1;        // Prozent
    bool online     = false;     // Abo steht
    Mode runModes[8];    uint8_t nRun = 0;
    Mode cleanModes[16]; uint8_t nClean = 0;
};

static RobotStatus  s_robot;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool     s_wifiUp = false;
static volatile bool     s_subscribing = false;     // Abo laeuft oder wird aufgebaut
static volatile uint32_t s_nextSubscribeMs = 0;     // UINT32_MAX = nicht verbinden (nach unpair)
static char              s_lastLine[80] = "";

static uint32_t nowMs() { return (uint32_t)(esp_timer_get_time() / 1000); }

// ---------------------------------------------------------------------------
//  Zeile fuer die Augen bauen
// ---------------------------------------------------------------------------
static const Mode *findMode(const Mode *list, uint8_t n, int mode)
{
    for (uint8_t i = 0; i < n; i++) if (list[i].mode == mode) return &list[i];
    return nullptr;
}

static bool hasTag(const Mode *m, uint16_t tag)
{
    if (!m) return false;
    for (uint8_t i = 0; i < m->ntags; i++) if (m->tags[i] == tag) return true;
    return false;
}

static const char *stateName(int s, const Mode *run)
{
    switch (s) {
    case 0x00: return "stopped";
    case 0x01: return hasTag(run, 0x4002) ? "mapping" : "running";   // RunMode-Tag Mapping
    case 0x02: return "paused";
    case 0x03: return "error";
    case 0x40: return "returning";    // SeekingCharger
    case 0x41: return "charging";
    case 0x42: return "docked";
    case 0x43:                        // EmptyingDustBin
    case 0x44:                        // CleaningMop
    case 0x45: return "station";      // FillingWaterTank
    case 0x46: return "mapping";      // UpdatingMaps
    default:   return "unknown";
    }
}

// CleanMode-Tags: 0x4000 DeepClean, 0x4001 Vacuum, 0x4002 Mop, 0x4003 VacuumThenMop
static const char *cleanName(const Mode *m)
{
    if (!m) return "-";
    bool vac = hasTag(m, 0x4001), mop = hasTag(m, 0x4002);
    if (hasTag(m, 0x4003) || (vac && mop)) return "vacuum_mop";
    if (mop)               return "mop";
    if (vac)               return "vacuum";
    if (hasTag(m, 0x4000)) return "deep";
    return "-";
}

static const char *errorGroup(int id)
{
    switch (id) {
    case 0x00: return "-";
    case 0x40: case 0x41: case 0x49: case 0x4C: case 0x4D: case 0x4E: return "lost";   // Dock nicht gefunden, steckt fest ...
    case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
    case 0x4A: case 0x4B:                                             return "tank";   // Behaelter, Wasser, Mopp
    case 0x48:                                                        return "lowbat";
    default:                                                          return "other";
    }
}

static void buildLine(char *out, size_t n)
{
    RobotStatus r;
    portENTER_CRITICAL(&s_mux);
    r = s_robot;
    portEXIT_CRITICAL(&s_mux);
    const Mode *run   = findMode(r.runModes, r.nRun, r.runMode);
    const Mode *clean = findMode(r.cleanModes, r.nClean, r.cleanMode);
    if (!r.online) { snprintf(out, n, "unknown -1 0 - -\n"); return; }
    snprintf(out, n, "%s %d 1 %s %s\n", stateName(r.opState, run), r.battery, cleanName(clean),
             r.opState == 0x03 ? errorGroup(r.errorId) : "-");
}

// ---------------------------------------------------------------------------
//  UART an die Augen
// ---------------------------------------------------------------------------
static void uartInit()
{
    uart_config_t cfg = {};
    cfg.baud_rate  = UART_BAUD;
    cfg.data_bits  = UART_DATA_8_BITS;
    cfg.parity     = UART_PARITY_DISABLE;
    cfg.stop_bits  = UART_STOP_BITS_1;
    cfg.flow_ctrl  = UART_HW_FLOWCTRL_DISABLE;
    cfg.source_clk = UART_SCLK_DEFAULT;
    const uart_port_t ports[2] = { UART_NUM_1, UART_NUM_2 };
    const int pins[2] = { UART_TX_D6, UART_TX_D7 };
    for (int i = 0; i < 2; i++) {
        ESP_ERROR_CHECK(uart_driver_install(ports[i], 256, 0, 0, nullptr, 0));
        ESP_ERROR_CHECK(uart_param_config(ports[i], &cfg));
        ESP_ERROR_CHECK(uart_set_pin(ports[i], pins[i], UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    }
}

static void uartTask(void *)
{
    char line[80];
    for (;;) {
        buildLine(line, sizeof(line));
        uart_write_bytes(UART_NUM_1, line, strlen(line));
        uart_write_bytes(UART_NUM_2, line, strlen(line));
        if (strcmp(line, s_lastLine) != 0) {
            strncpy(s_lastLine, line, sizeof(s_lastLine) - 1);
            line[strcspn(line, "\n")] = 0;
            ESP_LOGI(TAG, "-> Augen: %s", line);
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

// ---------------------------------------------------------------------------
//  TLV lesen (Attribut-Werte vom Roboter)
// ---------------------------------------------------------------------------
static bool readUint(TLV::TLVReader &r, int &out)
{
    if (r.GetType() == TLV::kTLVType_Null) { out = -1; return true; }
    uint32_t v;
    if (r.Get(v) != CHIP_NO_ERROR) return false;
    out = (int)v;
    return true;
}

// Liste von ModeOptionStruct: {0: label, 1: mode, 2: modeTags[{0: mfgCode, 1: value}]}
static uint8_t readModes(TLV::TLVReader &r, Mode *out, uint8_t max)
{
    uint8_t n = 0;
    TLV::TLVType outerList;
    if (r.GetType() != TLV::kTLVType_Array || r.EnterContainer(outerList) != CHIP_NO_ERROR) return 0;
    while (r.Next() == CHIP_NO_ERROR && n < max) {
        Mode m = {};
        TLV::TLVType outerStruct;
        if (r.EnterContainer(outerStruct) != CHIP_NO_ERROR) break;
        while (r.Next() == CHIP_NO_ERROR) {
            if (!TLV::IsContextTag(r.GetTag())) continue;
            switch (TLV::TagNumFromTag(r.GetTag())) {
            case 0: {
                CharSpan s;
                if (r.Get(s) == CHIP_NO_ERROR) snprintf(m.label, sizeof(m.label), "%.*s", (int)s.size(), s.data());
                break;
            }
            case 1: { int v; if (readUint(r, v)) m.mode = (uint8_t)v; break; }
            case 2: {
                TLV::TLVType outerTags;
                if (r.EnterContainer(outerTags) != CHIP_NO_ERROR) break;
                while (r.Next() == CHIP_NO_ERROR) {
                    TLV::TLVType outerTag;
                    if (r.EnterContainer(outerTag) != CHIP_NO_ERROR) break;
                    while (r.Next() == CHIP_NO_ERROR) {
                        int v;
                        if (TLV::IsContextTag(r.GetTag()) && TLV::TagNumFromTag(r.GetTag()) == 1 && readUint(r, v) &&
                            m.ntags < 4)
                            m.tags[m.ntags++] = (uint16_t)v;
                    }
                    r.ExitContainer(outerTag);
                }
                r.ExitContainer(outerTags);
                break;
            }
            default: break;
            }
        }
        r.ExitContainer(outerStruct);
        out[n++] = m;
    }
    r.ExitContainer(outerList);
    return n;
}

// ErrorStateStruct: {0: errorStateID, ...}
static int readErrorId(TLV::TLVReader &r)
{
    int id = 0;
    TLV::TLVType outer;
    if (r.GetType() != TLV::kTLVType_Structure || r.EnterContainer(outer) != CHIP_NO_ERROR) return 0;
    while (r.Next() == CHIP_NO_ERROR)
        if (TLV::IsContextTag(r.GetTag()) && TLV::TagNumFromTag(r.GetTag()) == 0) readUint(r, id);
    r.ExitContainer(outer);
    return id;
}

static void onAttribute(uint64_t, const app::ConcreteDataAttributePath &path, TLV::TLVReader *data)
{
    if (!data) return;
    TLV::TLVReader r;
    r.Init(*data);
    int v;
    if (path.mClusterId == RvcOperationalState::Id) {
        if (path.mAttributeId == RvcOperationalState::Attributes::OperationalState::Id && readUint(r, v)) {
            portENTER_CRITICAL(&s_mux); s_robot.opState = v; portEXIT_CRITICAL(&s_mux);
        } else if (path.mAttributeId == RvcOperationalState::Attributes::OperationalError::Id) {
            v = readErrorId(r);
            portENTER_CRITICAL(&s_mux); s_robot.errorId = v; portEXIT_CRITICAL(&s_mux);
            if (v) ESP_LOGW(TAG, "Roboter meldet Fehler 0x%02X (%s)", v, errorGroup(v));
        }
    } else if (path.mClusterId == RvcRunMode::Id || path.mClusterId == RvcCleanMode::Id) {
        bool isRun = path.mClusterId == RvcRunMode::Id;
        if (path.mAttributeId == RvcRunMode::Attributes::CurrentMode::Id && readUint(r, v)) {
            portENTER_CRITICAL(&s_mux);
            if (isRun) s_robot.runMode = v; else s_robot.cleanMode = v;
            portEXIT_CRITICAL(&s_mux);
        } else if (path.mAttributeId == RvcRunMode::Attributes::SupportedModes::Id) {
            static Mode tmp[16];
            uint8_t n = readModes(r, tmp, isRun ? 8 : 16);
            portENTER_CRITICAL(&s_mux);
            if (isRun) { memcpy(s_robot.runModes, tmp, sizeof(Mode) * n); s_robot.nRun = n; }
            else       { memcpy(s_robot.cleanModes, tmp, sizeof(Mode) * n); s_robot.nClean = n; }
            portEXIT_CRITICAL(&s_mux);
            for (uint8_t i = 0; i < n; i++)
                ESP_LOGI(TAG, "%s %u: \"%s\" (Tags %u, erster 0x%04X)", isRun ? "Laufmodus" : "Reinigungsmodus",
                         tmp[i].mode, tmp[i].label, tmp[i].ntags, tmp[i].ntags ? tmp[i].tags[0] : 0);
        }
    } else if (path.mClusterId == PowerSource::Id &&
               path.mAttributeId == PowerSource::Attributes::BatPercentRemaining::Id && readUint(r, v)) {
        portENTER_CRITICAL(&s_mux); s_robot.battery = v < 0 ? -1 : v / 2; portEXIT_CRITICAL(&s_mux);   // halbe Prozent
    }
}

// ---------------------------------------------------------------------------
//  Abo beim Roboter: Unterklasse, die nie aufgibt (das Original beendet nach 2 Fehlversuchen)
// ---------------------------------------------------------------------------
static void setOnline(bool on)
{
    portENTER_CRITICAL(&s_mux); s_robot.online = on; portEXIT_CRITICAL(&s_mux);
}

class BemoSubscription : public esp_matter::controller::subscribe_command {
public:
    using subscribe_command::subscribe_command;
    void OnSubscriptionEstablished(SubscriptionId id) override
    {
        subscribe_command::OnSubscriptionEstablished(id);
        setOnline(true);
        ESP_LOGI(TAG, "Abo steht, Roboter verbunden");
    }
    CHIP_ERROR OnResubscriptionNeeded(app::ReadClient *client, CHIP_ERROR cause) override
    {
        setOnline(false);
        ESP_LOGW(TAG, "Verbindung zum Roboter verloren (%s), baue Abo neu auf ...", ErrorStr(cause));
        return client->DefaultResubscribePolicy(cause);
    }
};

static void onSubscribeDone(uint64_t, uint32_t)
{
    setOnline(false);
    s_subscribing = false;
    if (s_nextSubscribeMs != UINT32_MAX) s_nextSubscribeMs = nowMs() + 10000;
    ESP_LOGW(TAG, "Abo beendet");
}

static void onSubscribeFailure(void *)
{
    setOnline(false);
    s_subscribing = false;
    if (s_nextSubscribeMs != UINT32_MAX) s_nextSubscribeMs = nowMs() + 30000;
    ESP_LOGW(TAG, "Roboter nicht erreichbar (nicht gekoppelt, aus oder anderes Netz). Neuer Versuch in 30 s");
}

static void startSubscription(intptr_t)
{
    if (s_subscribing) return;
    struct P { ClusterId c; AttributeId a; };
    static const P paths[] = {
        { RvcOperationalState::Id, RvcOperationalState::Attributes::OperationalState::Id },
        { RvcOperationalState::Id, RvcOperationalState::Attributes::OperationalError::Id },
        { RvcRunMode::Id,          RvcRunMode::Attributes::SupportedModes::Id },
        { RvcRunMode::Id,          RvcRunMode::Attributes::CurrentMode::Id },
        { RvcCleanMode::Id,        RvcCleanMode::Attributes::SupportedModes::Id },
        { RvcCleanMode::Id,        RvcCleanMode::Attributes::CurrentMode::Id },
        { PowerSource::Id,         PowerSource::Attributes::BatPercentRemaining::Id },
    };
    const size_t n = sizeof(paths) / sizeof(paths[0]);
    Platform::ScopedMemoryBufferWithSize<app::AttributePathParams> attr;
    Platform::ScopedMemoryBufferWithSize<app::EventPathParams> events;
    attr.Alloc(n);
    if (!attr.Get()) return;
    for (size_t i = 0; i < n; i++) attr[i] = app::AttributePathParams(paths[i].c, paths[i].a);   // alle Endpoints

    auto *cmd = Platform::New<BemoSubscription>(ROBOT_NODE_ID, std::move(attr), std::move(events), SUB_MIN_S,
                                                 SUB_MAX_S, true, onAttribute, nullptr, onSubscribeDone,
                                                 onSubscribeFailure);
    if (!cmd) return;
    s_subscribing = true;
    ESP_LOGI(TAG, "Verbinde mit dem Roboter und abonniere den Zustand ...");
    if (cmd->send_command() != ESP_OK) {      // send_command loescht cmd bei Fehler selbst
        s_subscribing = false;
        s_nextSubscribeMs = nowMs() + 30000;
    }
}

// ---------------------------------------------------------------------------
//  Geraete-Bescheinigung nicht pruefen: Viele Roboter haben Zertifikate, die der Controller nicht
//  kennt. Fuer ein Bastelprojekt im eigenen WLAN vertretbar.
// ---------------------------------------------------------------------------
class PermissiveVerifier : public Credentials::DeviceAttestationVerifier {
public:
    void VerifyAttestationInformation(const AttestationInfo &info,
                                      Callback::Callback<OnAttestationInformationVerification> *cb) override
    {
        cb->mCall(cb->mContext, info, Credentials::AttestationVerificationResult::kSuccess);
    }
    Credentials::AttestationVerificationResult ValidateCertificationDeclarationSignature(const ByteSpan &,
                                                                                         ByteSpan &) override
    {
        return Credentials::AttestationVerificationResult::kSuccess;
    }
    Credentials::AttestationVerificationResult
    ValidateCertificateDeclarationPayload(const ByteSpan &, const ByteSpan &, const Credentials::DeviceInfoForAttestation &) override
    {
        return Credentials::AttestationVerificationResult::kSuccess;
    }
    CHIP_ERROR VerifyNodeOperationalCSRInformation(const ByteSpan &, const ByteSpan &, const ByteSpan &,
                                                   const Crypto::P256PublicKey &, const ByteSpan &) override
    {
        return CHIP_NO_ERROR;
    }
    void CheckForRevokedDACChain(const AttestationInfo &info,
                                 Callback::Callback<OnAttestationInformationVerification> *cb) override
    {
        cb->mCall(cb->mContext, info, Credentials::AttestationVerificationResult::kSuccess);
    }
};
static PermissiveVerifier s_verifier;

static Controller::DeviceCommissioner *commissioner()
{
    return esp_matter::controller::matter_controller_client::get_instance().get_commissioner();
}

// ---------------------------------------------------------------------------
//  Koppeln
// ---------------------------------------------------------------------------
static void onPase(CHIP_ERROR err)
{
    if (err == CHIP_NO_ERROR) ESP_LOGI(TAG, "Sichere Verbindung zum Roboter steht, richte ein ...");
    else ESP_LOGE(TAG, "Koppeln fehlgeschlagen (%s). Code pruefen, Koppelmodus in der App offen?", ErrorStr(err));
}

static void onCommissioned(ScopedNodeId peer)
{
    ESP_LOGI(TAG, "Gekoppelt! Roboter hat NodeId 0x%" PRIX64, peer.GetNodeId());
    s_subscribing = false;
    s_nextSubscribeMs = nowMs() + 2000;
}

static void onCommissionFail(ScopedNodeId, CHIP_ERROR err, Controller::CommissioningStage stage,
                             std::optional<Credentials::AttestationVerificationResult>)
{
    ESP_LOGE(TAG, "Einrichten fehlgeschlagen in Schritt %d: %s", (int)stage, ErrorStr(err));
}

struct PairJob { char code[40]; char ip[48]; };

static void doPair(intptr_t arg)
{
    PairJob *job = (PairJob *)arg;
    if (job->ip[0] == 0) {
        if (esp_matter::controller::pairing_code(ROBOT_NODE_ID, job->code) != ESP_OK)
            ESP_LOGE(TAG, "Es laeuft schon ein Koppelvorgang: erst 'matter esp bemo stop'");
        else
            ESP_LOGI(TAG, "Suche den Roboter im Netz und kopple (bis zu 2 Minuten) ...");
    } else {
        SetupPayload payload;
        Inet::IPAddress addr;
        if (ManualSetupPayloadParser(job->code).populatePayload(payload) != CHIP_NO_ERROR) {
            ESP_LOGE(TAG, "Code \"%s\" nicht lesbar (11 oder 21 Ziffern)", job->code);
        } else if (!Inet::IPAddress::FromString(job->ip, addr)) {
            ESP_LOGE(TAG, "IP \"%s\" nicht lesbar", job->ip);
        } else if (commissioner()->GetPairingDelegate() != nullptr) {
            ESP_LOGE(TAG, "Es laeuft schon ein Koppelvorgang: erst 'matter esp bemo stop'");
        } else {
            RendezvousParameters params = RendezvousParameters()
                                              .SetSetupPINCode(payload.setUpPINCode)
                                              .SetPeerAddress(Transport::PeerAddress::UDP(addr, CHIP_PORT));
            commissioner()->RegisterPairingDelegate(&esp_matter::controller::pairing_command::get_instance());
            Controller::CommissioningParameters commissioning;
            CHIP_ERROR err = commissioner()->PairDevice(ROBOT_NODE_ID, params, commissioning);
            if (err != CHIP_NO_ERROR) {
                commissioner()->RegisterPairingDelegate(nullptr);
                ESP_LOGE(TAG, "Koppeln nicht gestartet: %s", ErrorStr(err));
            } else {
                ESP_LOGI(TAG, "Kopple mit %s ...", job->ip);
            }
        }
    }
    Platform::Delete(job);
}

class DiscoveryLogger : public Controller::DeviceDiscoveryDelegate {
public:
    void OnDiscoveredDevice(const Dnssd::CommissionNodeData &d) override
    {
        char ip[Inet::IPAddress::kMaxStringLength] = "?";
        if (d.numIPs > 0) d.ipAddress[0].ToString(ip);
        ESP_LOGI(TAG, "Gefunden: %s  IP %s  Port %u  Diskriminator %u  Koppelmodus %s", d.instanceName, ip, d.port,
                 d.longDiscriminator, d.commissioningMode ? "offen" : "zu");
    }
};
static DiscoveryLogger s_discovery;

static void doSearch(intptr_t)
{
    commissioner()->RegisterDeviceDiscoveryDelegate(&s_discovery);
    Dnssd::DiscoveryFilter filter(Dnssd::DiscoveryFilterType::kNone);
    CHIP_ERROR err = commissioner()->DiscoverCommissionableNodes(filter);
    if (err == CHIP_NO_ERROR) ESP_LOGI(TAG, "Suche laeuft. Gefundene Geraete erscheinen hier, Ende mit 'stop'.");
    else ESP_LOGE(TAG, "Suche nicht gestartet: %s", ErrorStr(err));
}

static void doStop(intptr_t)
{
    commissioner()->RegisterDeviceDiscoveryDelegate(nullptr);
    commissioner()->StopCommissionableDiscovery();
    commissioner()->StopPairing(ROBOT_NODE_ID);
    commissioner()->RegisterPairingDelegate(nullptr);
    ESP_LOGI(TAG, "Koppeln und Suche gestoppt");
}

static void doUnpair(intptr_t)
{
    s_nextSubscribeMs = UINT32_MAX;     // bis zum naechsten Koppeln nicht mehr verbinden
    esp_matter::controller::send_shutdown_subscriptions(ROBOT_NODE_ID);
    setOnline(false);
    if (esp_matter::controller::unpair_device(ROBOT_NODE_ID) == ESP_OK)
        ESP_LOGI(TAG, "Entkopple den Roboter ...");
    else
        ESP_LOGE(TAG, "Entkoppeln nicht moeglich (Roboter erreichbar?)");
}

// ---------------------------------------------------------------------------
//  WLAN
// ---------------------------------------------------------------------------
static const char *reasonText(int r)
{
    switch (r) {
    case WIFI_REASON_NO_AP_FOUND:           return "Netz nicht gefunden (Name falsch, 5 GHz, zu weit weg oder keine Antenne)";
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:     return "Passwort falsch";
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_ASSOC_EXPIRE:          return "Router antwortet nicht (Signal schwach?)";
    case WIFI_REASON_BEACON_TIMEOUT:        return "Signal verloren";
    case WIFI_REASON_ASSOC_LEAVE:           return "selbst getrennt";
    default:                                return "siehe wifi_err_reason_t in ESP-IDF";
    }
}

static void onWifiEvent(void *, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        auto *e = (wifi_event_sta_disconnected_t *)data;
        static int lastReason = -1;
        static uint32_t lastLog = 0;
        if (s_wifiUp || e->reason != lastReason || nowMs() - lastLog > 15000) {
            ESP_LOGW(TAG, "WLAN-Abbruch, Grund %d: %s", e->reason, reasonText(e->reason));
            lastReason = e->reason;
            lastLog = nowMs();
        }
        s_wifiUp = false;
        setOnline(false);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        auto *e = (ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "WLAN verbunden, IP " IPSTR, IP2STR(&e->ip_info.ip));
        esp_wifi_set_ps(WIFI_PS_NONE);           // keine Funkpausen: Abo bleibt stabil
        s_wifiUp = true;
        if (s_nextSubscribeMs != UINT32_MAX) s_nextSubscribeMs = nowMs() + 3000;
    }
}

static void wifiScan()
{
    wifi_scan_config_t cfg = {};
    if (esp_wifi_scan_start(&cfg, true) != ESP_OK) { ESP_LOGE(TAG, "Scan nicht moeglich"); return; }
    uint16_t n = 20;
    static wifi_ap_record_t aps[20];
    esp_wifi_scan_get_ap_records(&n, aps);
    printf("%u WLANs gefunden:\n", n);
    for (uint16_t i = 0; i < n; i++)
        printf("  %-32s  %4d dBm  Kanal %2u\n", (const char *)aps[i].ssid, aps[i].rssi, aps[i].primary);
}

static void wifiInfo()
{
    wifi_config_t cfg = {};
    esp_wifi_get_config(WIFI_IF_STA, &cfg);
    printf("Gespeichertes WLAN: \"%s\"\n", (const char *)cfg.sta.ssid);
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK)
        printf("Verbunden, Signal %d dBm, Kanal %u\n", ap.rssi, ap.primary);
    else
        printf("Nicht verbunden\n");
}

// Ueberwacht WLAN und Abo
static void supervisorTask(void *)
{
    uint32_t lastWifiTry = nowMs();
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        uint32_t now = nowMs();
        if (!s_wifiUp && now - lastWifiTry > 20000) {
            lastWifiTry = now;
            wifi_config_t cfg = {};
            if (esp_wifi_get_config(WIFI_IF_STA, &cfg) == ESP_OK && cfg.sta.ssid[0]) {
                ESP_LOGI(TAG, "Verbinde mit gespeichertem WLAN \"%s\" ...", (const char *)cfg.sta.ssid);
                esp_wifi_connect();
            } else {
                ESP_LOGW(TAG, "Kein WLAN gespeichert: matter esp wifi connect <ssid> <passwort>");
            }
        }
        if (s_wifiUp && !s_subscribing && s_nextSubscribeMs != UINT32_MAX && now >= s_nextSubscribeMs) {
            s_nextSubscribeMs = now + 30000;
            DeviceLayer::PlatformMgr().ScheduleWork(startSubscription, 0);
        }
    }
}

// ---------------------------------------------------------------------------
//  Konsole: matter esp bemo ...
// ---------------------------------------------------------------------------
static esp_matter::console::engine s_bemo;

static esp_err_t cmdPair(int argc, char **argv)
{
    if (argc != 1) { printf("Aufruf: matter esp bemo pair <code>\n"); return ESP_ERR_INVALID_ARG; }
    PairJob *job = Platform::New<PairJob>();
    snprintf(job->code, sizeof(job->code), "%s", argv[0]);
    job->ip[0] = 0;
    s_nextSubscribeMs = 0;
    DeviceLayer::PlatformMgr().ScheduleWork(doPair, (intptr_t)job);
    return ESP_OK;
}

static esp_err_t cmdPairIp(int argc, char **argv)
{
    if (argc != 2) { printf("Aufruf: matter esp bemo pair-ip <ip> <code>\n"); return ESP_ERR_INVALID_ARG; }
    PairJob *job = Platform::New<PairJob>();
    snprintf(job->ip, sizeof(job->ip), "%s", argv[0]);
    snprintf(job->code, sizeof(job->code), "%s", argv[1]);
    s_nextSubscribeMs = 0;
    DeviceLayer::PlatformMgr().ScheduleWork(doPair, (intptr_t)job);
    return ESP_OK;
}

static esp_err_t cmdSearch(int, char **) { DeviceLayer::PlatformMgr().ScheduleWork(doSearch, 0); return ESP_OK; }
static esp_err_t cmdStop(int, char **)   { DeviceLayer::PlatformMgr().ScheduleWork(doStop, 0);   return ESP_OK; }
static esp_err_t cmdUnpair(int, char **) { DeviceLayer::PlatformMgr().ScheduleWork(doUnpair, 0); return ESP_OK; }
static esp_err_t cmdScan(int, char **)   { wifiScan(); return ESP_OK; }
static esp_err_t cmdWlan(int, char **)   { wifiInfo(); return ESP_OK; }

static esp_err_t cmdStatus(int, char **)
{
    static RobotStatus r;
    portENTER_CRITICAL(&s_mux);
    r = s_robot;
    portEXIT_CRITICAL(&s_mux);
    char line[80];
    buildLine(line, sizeof(line));
    line[strcspn(line, "\n")] = 0;
    const Mode *clean = findMode(r.cleanModes, r.nClean, r.cleanMode);
    printf("BEMO-Bruecke Version %s\n", BEMO_VERSION);
    printf("WLAN:    %s\n", s_wifiUp ? "verbunden" : "nicht verbunden");
    printf("Roboter: %s\n", r.online ? "Abo steht" : (s_subscribing ? "verbinde ..." : "nicht verbunden"));
    printf("Zustand: %d, Fehler 0x%02X, Laufmodus %d, Reinigungsmodus %d (\"%s\")\n", r.opState, r.errorId,
           r.runMode, r.cleanMode, clean ? clean->label : "?");
    printf("An die Augen: %s\n", line);
    return ESP_OK;
}

static esp_err_t bemoDispatch(int argc, char **argv)
{
    if (argc <= 0) {
        s_bemo.for_each_command(esp_matter::console::print_description, nullptr);
        return ESP_OK;
    }
    return s_bemo.exec_command(argc, argv);
}

static void registerConsole()
{
    static const esp_matter::console::command_t sub[] = {
        { "pair",    "Koppeln: matter esp bemo pair <code>",                cmdPair },
        { "pair-ip", "Koppeln mit IP: matter esp bemo pair-ip <ip> <code>", cmdPairIp },
        { "suche",   "Koppelbare Geraete im Netz anzeigen",                 cmdSearch },
        { "stop",    "Koppeln/Suche abbrechen",                             cmdStop },
        { "status",  "WLAN, Abo und Zeile an die Augen",                    cmdStatus },
        { "unpair",  "Kopplung beim Roboter entfernen",                     cmdUnpair },
        { "scan",    "WLANs in Reichweite",                                 cmdScan },
        { "wlan",    "Gespeichertes WLAN und Signal",                       cmdWlan },
    };
    s_bemo.register_commands(sub, sizeof(sub) / sizeof(sub[0]));
    static const esp_matter::console::command_t top = { "bemo", "BEMO-Bruecke: matter esp bemo <befehl>", bemoDispatch };
    esp_matter::console::add_commands(&top, 1);
}

// ---------------------------------------------------------------------------
static void app_event_cb(const ChipDeviceEvent *, intptr_t) {}

extern "C" void app_main()
{
    nvs_flash_init();
    uartInit();
    xTaskCreate(uartTask, "augen", 4096, nullptr, 5, nullptr);   // sendet sofort, auch ohne WLAN

    esp_matter::console::diagnostics_register_commands();
    esp_matter::console::wifi_register_commands();
    esp_matter::console::factoryreset_register_commands();
    esp_matter::console::init();
    esp_matter::console::controller_register_commands();
    registerConsole();

    esp_err_t err = esp_matter::start(app_event_cb);
    ABORT_APP_ON_FAILURE(err == ESP_OK, ESP_LOGE(TAG, "Matter startet nicht, Fehler %d", err));

    esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, onWifiEvent, nullptr);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, onWifiEvent, nullptr);

    esp_matter::lock::chip_stack_lock(portMAX_DELAY);
    auto &client = esp_matter::controller::matter_controller_client::get_instance();
    client.init(CTRL_NODE_ID, CTRL_FABRIC_ID, CTRL_LISTEN);
    client.setup_commissioner();
    commissioner()->SetDeviceAttestationVerifier(&s_verifier);
    esp_matter::controller::pairing_command::get_instance().set_callbacks({ onPase, onCommissioned, onCommissionFail });
    esp_matter::controller::pairing_command::get_instance().set_icd_registration(false);
    esp_matter::lock::chip_stack_unlock();

    xTaskCreate(supervisorTask, "bemo", 4096, nullptr, 4, nullptr);
    ESP_LOGI(TAG, "BEMO-Bruecke bereit (Version %s, sendet auf D6 und D7). Befehle: matter esp bemo pair | pair-ip | "
                  "suche | stop | status | unpair | scan | wlan", BEMO_VERSION);
}
