// SPDX-License-Identifier: GPL-3.0-or-later
//
// Matter: a bridge that is added over the home's network, and below it an endpoint
// for each key of each device that is shown. What a device reads hangs together:
// its first reading has the name, the battery and the others.
//
// All that changes an endpoint is done by the home task with Matter's own lock, so
// that no app ever reads half a bridge: one that finds a device missing takes its
// room and its automations away for good.
extern "C" {
#include "nb_features.h"
}

#ifdef USE_MATTER

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <atomic>
#include <new>

#include <app-common/zap-generated/attributes/Accessors.h>
#include <app/EventLogging.h>
#include <app/clusters/boolean-state-server/BooleanStateCluster.h>
#include <app/clusters/network-commissioning/NetworkCommissioningCluster.h>
#include <app/clusters/occupancy-sensor-server/OccupancySensingCluster.h>
#include <app/clusters/power-source-server/power-source-server.h>
#include <app/clusters/smoke-co-alarm-server/SmokeCoAlarmCluster.h>
#include <app/clusters/switch-server/CodegenIntegration.h>
#include <app/clusters/switch-server/SwitchCluster.h>
#include <app/clusters/window-covering-server/window-covering-server.h>
#include <app/persistence/AttributePersistenceProviderInstance.h>
#include <app/persistence/DefaultAttributePersistenceProvider.h>
#include <app/server/Server.h>
#include <crypto/CHIPCryptoPAL.h>
#include <data_model_provider/clusters/boolean_state/integration.h>
#include <data_model_provider/clusters/general_commissioning/integration.h>
#include <data_model_provider/clusters/illuminance_measurement/integration.h>
#include <data_model_provider/clusters/occupancy_sensing/integration.h>
#include <data_model_provider/clusters/pressure_measurement/integration.h>
#include <data_model_provider/clusters/relative_humidity_measurement/integration.h>
#include <data_model_provider/clusters/temperature_measurement/integration.h>
#include <data_model_provider/esp_matter_data_model_provider.h>
#include <esp_matter.h>
#include <esp_matter_providers.h>
#include <inet/EndpointQueueFilter.h>
#include <inet/UDPEndPointImpl.h>
#include <platform/CommissionableDataProvider.h>
#include <platform/DeviceControlServer.h>
#include <platform/ESP32/ConfigurationManagerImpl.h>
#include <platform/NetworkCommissioning.h>
#include <platform/internal/GenericDeviceInstanceInfoProvider.h>
#include <setup_payload/OnboardingCodesUtil.h>

#include "esp_attr.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "lwip/memp.h"
#include "lwip/pbuf.h"
#include "lwip/udp.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "nvs.h"
extern "C" {
#include "home_app.h"
#include "home_list.h"
#include "nb_net.h"
}

using namespace esp_matter;
using namespace chip::app::Clusters;
using chip::app::DataModel::MakeNullable;
using Lock = esp_matter::lock::ScopedChipStackLock;

static const char *TAG = "matter";

#define FIRST_BRIDGED HOME_FIRST_EP     // 0 is the bridge, 1 what holds the devices
#define MAX_PARTS 130
#define WINDOW_S (15 * 60)              // as long as one may be open beside a pairing
#define CT_MIN 153                      // mireds, 6500 K
#define CT_MAX 500                      // 2000 K
#define BATTERY_LOW 20
#define BATTERY_EMPTY 5

static_assert(CONFIG_ESP_MATTER_MAX_DYNAMIC_ENDPOINT_COUNT >= MAX_PARTS + 2, "boards/sdkconfig.matter");
static_assert(CONFIG_MAX_EXCHANGE_CONTEXTS >= 32, "a scene of an app's takes one for each lamp: boards/sdkconfig.matter");

extern "C" char nb_matter_device_name[33];
char nb_matter_device_name[33];

// ---- What the SDK takes and stores for itself ------------------------------------------

// Its data model takes several KB for each device.
extern "C" void *__wrap__Z21esp_matter_mem_callocjj(size_t n, size_t size)
{
    return heap_caps_calloc_prefer(n, size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

extern "C" void *__wrap__Z22esp_matter_mem_reallocPvj(void *p, size_t size)
{
    return heap_caps_realloc_prefer(p, size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

// Every message it sends takes a packet of the largest size from lwIP, and keeps it
// until the other end has confirmed it: a scene for 45 lamps took 70 KB of the internal
// memory, which is all there is. Nobody else asks for many of this kind.
#if CONFIG_NB_BOARD_EMULATOR
#define PACKETS_IN_PSRAM 0      // QEMU's SHA doesn't read from there as the chip's does, and no app can sign in
#else
#define PACKETS_IN_PSRAM 1
#endif
extern "C" void *__real_memp_malloc(memp_t type);
extern "C" void *__wrap_memp_malloc(memp_t type)
{
    void *p = NULL;
#if MEMP_MEM_MALLOC && !MEMP_STATS && !MEMP_OVERFLOW_CHECK
    if (type == MEMP_PBUF_POOL && PACKETS_IN_PSRAM) { // is given back by free()
        p = heap_caps_malloc(LWIP_MEM_ALIGN_SIZE(memp_pools[type]->size), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
#else
#error "look at lwIP's memp.c again"
#endif
    return p ? p : __real_memp_malloc(type);
}

// And what came in waits for its turn in the buffer that Wi-Fi received it into, of
// which there are 32. It gets a copy instead, and Wi-Fi has its own back at once.
// lwIP's task; the SDK's own function, by its C++ name.
extern "C" void _ZN4chip4Inet19UDPEndPointImplLwIP21LwIPReceiveUDPMessageEPvP7udp_pcbP4pbufPK7ip_addrt(
    void *arg, udp_pcb *pcb, pbuf *p, const ip_addr_t *from, u16_t port);
#define sdk_udp_came _ZN4chip4Inet19UDPEndPointImplLwIP21LwIPReceiveUDPMessageEPvP7udp_pcbP4pbufPK7ip_addrt

static void our_udp_came(void *arg, udp_pcb *pcb, pbuf *p, const ip_addr_t *from, u16_t port)
{
    pbuf *copy = p ? pbuf_alloc(PBUF_RAW, p->tot_len, PBUF_POOL) : NULL;
    if (copy && !copy->next && pbuf_copy(copy, p) == ERR_OK) {
        pbuf_free(p);
        p = copy;
    } else if (copy) {
        pbuf_free(copy);
    }
    sdk_udp_came(arg, pcb, p, from, port);
}

// The SDK ends the program when its queue has no room for one more. Without a copy
// Wi-Fi's 32 buffers keep it from that, and a cable nothing: anybody in the home's
// network who sends many at once would make the bridge start anew. So beyond this many
// they are dropped, and whoever means it sends again.
#define WAITING_MAX 64
static_assert(CONFIG_MAX_EVENT_QUEUE_SIZE >= WAITING_MAX + 32, "its own events need room beside them: boards/sdkconfig.matter");

class Waiting : public chip::Inet::EndpointQueueFilter {
public:
    FilterOutcome FilterBeforeEnqueue(const void *, const chip::Inet::IPPacketInfo &, const chip::System::PacketBufferHandle &) override
    {
        if (n_.load() >= WAITING_MAX) {
            return kDropPacket;
        }
        n_++;
        return kAllowPacket;
    }
    FilterOutcome FilterAfterDequeue(const void *, const chip::Inet::IPPacketInfo &, const chip::System::PacketBufferHandle &) override
    {
        n_--;
        return kAllowPacket;
    }

private:
    std::atomic<int> n_{0};
};
static Waiting s_waiting;

extern "C" void __real_udp_recv(udp_pcb *pcb, udp_recv_fn came, void *arg);
extern "C" void __wrap_udp_recv(udp_pcb *pcb, udp_recv_fn came, void *arg)
{
    __real_udp_recv(pcb, came == sdk_udp_came ? our_udp_came : came, arg);
}

// What a device is at is for the device to say, and it says so after every start.
// So nothing of theirs is stored: the SDK would write the flash at each switching
// of a lamp, and keep some four entries for each endpoint beside the bridge's own
// settings, which a large home fills.
namespace esp_matter {
namespace attribute {
esp_err_t real_get(uint16_t, uint32_t, uint32_t, esp_matter_attr_val_t &) asm("__real__ZN10esp_matter9attribute16get_val_from_nvsEtmmR19esp_matter_attr_val");
esp_err_t real_store(uint16_t, uint32_t, uint32_t, const esp_matter_attr_val_t &) asm("__real__ZN10esp_matter9attribute16store_val_in_nvsEtmmRK19esp_matter_attr_val");
esp_err_t real_erase(uint16_t, uint32_t, uint32_t) asm("__real__ZN10esp_matter9attribute16erase_val_in_nvsEtmm");
esp_err_t our_get(uint16_t, uint32_t, uint32_t, esp_matter_attr_val_t &) asm("__wrap__ZN10esp_matter9attribute16get_val_from_nvsEtmmR19esp_matter_attr_val");
esp_err_t our_store(uint16_t, uint32_t, uint32_t, const esp_matter_attr_val_t &) asm("__wrap__ZN10esp_matter9attribute16store_val_in_nvsEtmmRK19esp_matter_attr_val");
esp_err_t our_erase(uint16_t, uint32_t, uint32_t) asm("__wrap__ZN10esp_matter9attribute16erase_val_in_nvsEtmm");

esp_err_t our_get(uint16_t ep, uint32_t cluster, uint32_t attr, esp_matter_attr_val_t &v)
{
    return ep < FIRST_BRIDGED ? real_get(ep, cluster, attr, v) : ESP_ERR_NVS_NOT_FOUND;
}
esp_err_t our_store(uint16_t ep, uint32_t cluster, uint32_t attr, const esp_matter_attr_val_t &v)
{
    return ep < FIRST_BRIDGED ? real_store(ep, cluster, attr, v) : ESP_OK;
}
esp_err_t our_erase(uint16_t ep, uint32_t cluster, uint32_t attr)
{
    return ep < FIRST_BRIDGED ? real_erase(ep, cluster, attr) : ESP_OK;
}
} // namespace attribute
} // namespace esp_matter

// The SDK keeps the clusters of all devices in one list and looks for each from its
// beginning, twice for every cluster there is whenever anything that changed is told.
// With 80 parts that was so slow that an app gave up waiting for an answer. So where each
// was found is remembered, and what isn't there as well. With Matter's lock held.
namespace {

using Registry = chip::app::ServerClusterInterfaceRegistry;
using chip::app::ConcreteClusterPath;
using chip::app::ServerClusterInterface;

struct Known {
    chip::ClusterId cluster;
    chip::EndpointId ep;
    bool used;
    ServerClusterInterface *what;       // NULL: there is none
};
constexpr size_t KNOWN = 2048;          // 130 parts have some 900
Known s_known[KNOWN];
size_t s_known_n;

Known *known(const ConcreteClusterPath &path)
{
    size_t i = (path.mClusterId * 0x9E3779B1u + path.mEndpointId * 0x85EBCA77u) >> 21;
    while (s_known[i].used && (s_known[i].cluster != path.mClusterId || s_known[i].ep != path.mEndpointId)) {
        i = (i + 1) % KNOWN;
    }
    return &s_known[i];
}

void know(const ConcreteClusterPath &path, ServerClusterInterface *what)
{
    Known *k = known(path);
    if (!k->used && s_known_n >= KNOWN / 4 * 3) {       // the numbers of devices that are gone stay in it
        memset(s_known, 0, sizeof(s_known));
        s_known_n = 0;
        k = known(path);
    }
    s_known_n += !k->used;
    *k = {path.mClusterId, path.mEndpointId, true, what};
}

} // namespace

ServerClusterInterface *real_find(Registry *, const ConcreteClusterPath &) asm("__real__ZN4chip3app30ServerClusterInterfaceRegistry3GetERKNS0_19ConcreteClusterPathE");
ServerClusterInterface *our_find(Registry *, const ConcreteClusterPath &) asm("__wrap__ZN4chip3app30ServerClusterInterfaceRegistry3GetERKNS0_19ConcreteClusterPathE");
CHIP_ERROR real_enter(Registry *, chip::app::ServerClusterRegistration &) asm("__real__ZN4chip3app30ServerClusterInterfaceRegistry8RegisterERNS0_25ServerClusterRegistrationE");
CHIP_ERROR our_enter(Registry *, chip::app::ServerClusterRegistration &) asm("__wrap__ZN4chip3app30ServerClusterInterfaceRegistry8RegisterERNS0_25ServerClusterRegistrationE");
CHIP_ERROR real_strike(Registry *, ServerClusterInterface *, chip::app::ClusterShutdownType)
    asm("__real__ZN4chip3app30ServerClusterInterfaceRegistry10UnregisterEPNS0_22ServerClusterInterfaceENS0_19ClusterShutdownTypeE");
CHIP_ERROR our_strike(Registry *, ServerClusterInterface *, chip::app::ClusterShutdownType)
    asm("__wrap__ZN4chip3app30ServerClusterInterfaceRegistry10UnregisterEPNS0_22ServerClusterInterfaceENS0_19ClusterShutdownTypeE");

ServerClusterInterface *our_find(Registry *all, const ConcreteClusterPath &path)
{
    const Known *k = known(path);
    if (k->used) {
        return k->what;
    }
    ServerClusterInterface *what = real_find(all, path);
    know(path, what);
    return what;
}
CHIP_ERROR our_enter(Registry *all, chip::app::ServerClusterRegistration &r)
{
    const CHIP_ERROR err = real_enter(all, r);
    if (err == CHIP_NO_ERROR) {
        for (const ConcreteClusterPath &path : r.serverClusterInterface->GetPaths()) {
            know(path, r.serverClusterInterface);
        }
    }
    return err;
}
CHIP_ERROR our_strike(Registry *all, ServerClusterInterface *what, chip::app::ClusterShutdownType how)
{
    const CHIP_ERROR err = real_strike(all, what, how);
    if (err == CHIP_NO_ERROR) {
        for (const ConcreteClusterPath &path : what->GetPaths()) {
            know(path, NULL);
        }
    }
    return err;
}

// Wi-Fi is nb_net's alone. The SDK would set it up and change its mode at the start,
// and connect by itself whenever it is lost.
CHIP_ERROR no_stack() asm("__wrap__ZN4chip11DeviceLayer8Internal10ESP32Utils13InitWiFiStackEv");
CHIP_ERROR no_wifi(void *) asm("__wrap__ZN4chip11DeviceLayer23ConnectivityManagerImpl8InitWiFiEv");
void no_events(void *, const chip::DeviceLayer::ChipDeviceEvent *)
    asm("__wrap__ZN4chip11DeviceLayer23ConnectivityManagerImpl19OnWiFiPlatformEventEPKNS0_15ChipDeviceEventE");

CHIP_ERROR no_stack()
{
    return CHIP_NO_ERROR;
}
CHIP_ERROR no_wifi(void *)
{
    return CHIP_NO_ERROR;
}
void no_events(void *, const chip::DeviceLayer::ChipDeviceEvent *)
{
}

namespace {

// The same for clusters that keep their attributes themselves.
class OwnAttributesOnly : public chip::app::DefaultAttributePersistenceProvider {
public:
    CHIP_ERROR WriteValue(const chip::app::ConcreteAttributePath &path, const chip::ByteSpan &value) override
    {
        if (path.mEndpointId >= FIRST_BRIDGED) {
            return CHIP_NO_ERROR;
        }
        ReturnErrorOnFailure(ready());
        return DefaultAttributePersistenceProvider::WriteValue(path, value);
    }
    CHIP_ERROR ReadValue(const chip::app::ConcreteAttributePath &path, chip::MutableByteSpan &value) override
    {
        if (path.mEndpointId >= FIRST_BRIDGED) {
            return CHIP_ERROR_PERSISTED_STORAGE_VALUE_NOT_FOUND;
        }
        ReturnErrorOnFailure(ready());
        return DefaultAttributePersistenceProvider::ReadValue(path, value);
    }

private:
    // The server has its storage only once it is being started, which is after
    // this has to be in place.
    CHIP_ERROR ready() { return Init(&chip::Server::GetInstance().GetPersistentStorage()); }
};

// ---- Who the bridge is, and its code ------------------------------------------------------

constexpr uint32_t kIterations = 1000;
constexpr size_t kSalt = 16;

class Codes : public chip::DeviceLayer::CommissionableDataProvider {
public:
    CHIP_ERROR Init(uint32_t passcode, uint16_t discriminator, const uint8_t salt[kSalt])
    {
        mPasscode = passcode;
        mDiscriminator = discriminator;
        memcpy(mSalt, salt, kSalt);
        chip::Crypto::Spake2pVerifier verifier;
        ReturnErrorOnFailure(verifier.Generate(kIterations, chip::ByteSpan(mSalt), mPasscode));
        chip::MutableByteSpan out(mVerifier);
        ReturnErrorOnFailure(verifier.Serialize(out));
        mVerifierLen = out.size();
        return CHIP_NO_ERROR;
    }
    CHIP_ERROR GetSetupDiscriminator(uint16_t &d) override { d = mDiscriminator; return CHIP_NO_ERROR; }
    CHIP_ERROR SetSetupDiscriminator(uint16_t) override { return CHIP_ERROR_NOT_IMPLEMENTED; }
    CHIP_ERROR GetSpake2pIterationCount(uint32_t &n) override { n = kIterations; return CHIP_NO_ERROR; }
    CHIP_ERROR GetSpake2pSalt(chip::MutableByteSpan &to) override { return chip::CopySpanToMutableSpan(chip::ByteSpan(mSalt), to); }
    CHIP_ERROR GetSpake2pVerifier(chip::MutableByteSpan &to, size_t &len) override
    {
        len = mVerifierLen;
        return chip::CopySpanToMutableSpan(chip::ByteSpan(mVerifier, mVerifierLen), to);
    }
    CHIP_ERROR GetSetupPasscode(uint32_t &p) override { p = mPasscode; return CHIP_NO_ERROR; }
    CHIP_ERROR SetSetupPasscode(uint32_t) override { return CHIP_ERROR_NOT_IMPLEMENTED; }

private:
    uint32_t mPasscode = 0;
    uint16_t mDiscriminator = 0;
    uint8_t mSalt[kSalt] = {};
    uint8_t mVerifier[chip::Crypto::kSpake2p_VerifierSerialized_Length] = {};
    size_t mVerifierLen = 0;
};

// In place of the SDK's own words for a product that is being tried out.
class Bridge : public chip::DeviceLayer::Internal::GenericDeviceInstanceInfoProvider<chip::DeviceLayer::Internal::ESP32Config> {
public:
    Bridge() : GenericDeviceInstanceInfoProvider(chip::DeviceLayer::ConfigurationManagerImpl::GetDefaultInstance()) {}
    CHIP_ERROR GetVendorName(char *to, size_t n) override { return copy("NamiBridge32", to, n); }
    CHIP_ERROR GetProductName(char *to, size_t n) override { return copy(nb_matter_device_name, to, n); }
    CHIP_ERROR GetSerialNumber(char *to, size_t n) override
    {
        uint8_t mac[6];
        char serial[13];
        nb_net_base_mac(mac);
        snprintf(serial, sizeof(serial), "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        return copy(serial, to, n);
    }

private:
    static CHIP_ERROR copy(const char *s, char *to, size_t n)
    {
        VerifyOrReturnError(strlen(s) < n, CHIP_ERROR_BUFFER_TOO_SMALL);
        strcpy(to, s);
        return CHIP_NO_ERROR;
    }
};

// A curtain that is told where to go: by the percent it is open, where Matter has
// hundredths of a percent it is closed.
void cover_goes(uint16_t ep, int open)
{
    const zb_light_t nothing = {.on = -1, .dim = -1, .ct = -1, .hue = -1, .sat = -1, .x = -1, .y = -1};
    home_who_t who;
    if (!home_who(ep, 0, 0, &who)) {
        return;
    }
    const char *why = who.there ? nb_bridge_home_cover(who.ieee, who.is.ep, open) : "away";
    if (why) {
        ESP_LOGW(TAG, "%s/%u didn't get where it is to go: %s", who.ieee, who.is.ep, why);
    }
    home_wants(ep, 0, 0, &nothing, open);
}

class Cover : public WindowCovering::Delegate {
public:
    explicit Cover(chip::EndpointId ep) { SetEndpoint(ep); }
    CHIP_ERROR HandleMovement(WindowCovering::WindowCoveringType) override
    {
        chip::app::DataModel::Nullable<chip::Percent100ths> to;
        WindowCovering::Attributes::TargetPositionLiftPercent100ths::Get(mEndpoint, to);
        if (!to.IsNull()) {
            cover_goes(mEndpoint, 100 - (to.Value() + 50) / 100);
        }
        return CHIP_NO_ERROR;
    }
    CHIP_ERROR HandleStopMotion() override
    {
        cover_goes(mEndpoint, ZB_HOME_STOP);
        return CHIP_NO_ERROR;
    }
};

typedef struct {
    Cover *cover[ZB_HOME_PARTS];
} own_t;

OwnAttributesOnly s_kept;
Codes s_codes;
node_t *s_node;
endpoint_t *s_holder;       // the aggregator
bool s_making;              // what the SDK sets meanwhile is nobody's wish

// 1 to 99999998, and none of those that are too easy to guess (Matter 5.1.7.1).
bool passcode_ok(uint32_t p)
{
    return p && p <= 99999998 && p % 11111111 && p != 12345678 && p != 87654321;
}

bool load_codes()
{
    char pass[12], disc[8], salt_hex[2 * kSalt + 1];
    uint8_t salt[kSalt];
    uint32_t passcode = 0;
    uint16_t discriminator = 0;
    bool had = home_setting("mt_pass", pass, sizeof(pass)) && home_setting("mt_disc", disc, sizeof(disc)) &&
               home_setting("mt_salt", salt_hex, sizeof(salt_hex)) && strlen(salt_hex) == 2 * kSalt;
    for (size_t i = 0; had && i < kSalt; i++) {
        unsigned v;
        had = sscanf(salt_hex + 2 * i, "%2x", &v) == 1;
        salt[i] = (uint8_t)v;
    }
    if (had) {
        passcode = strtoul(pass, NULL, 10);
        discriminator = strtoul(disc, NULL, 10) & 0xFFF;
    }
    if (!had || !passcode_ok(passcode)) {
        do {
            passcode = esp_random() % 100000000;
        } while (!passcode_ok(passcode));
        discriminator = esp_random() & 0xFFF;
        esp_fill_random(salt, sizeof(salt));
        snprintf(pass, sizeof(pass), "%08u", (unsigned)passcode);
        snprintf(disc, sizeof(disc), "%u", discriminator);
        for (size_t i = 0; i < kSalt; i++) {
            snprintf(salt_hex + 2 * i, 3, "%02x", salt[i]);
        }
        const char *const keys[] = {"mt_pass", "mt_disc", "mt_salt"}, *const values[] = {pass, disc, salt_hex};
        if (!home_setting_put(keys, values, 3)) {
            return false; // or the code would be another one after the next start
        }
    }
    return s_codes.Init(passcode, discriminator, salt) == CHIP_NO_ERROR;
}

// ---- What an app asks for; by Matter's task, with its lock -------------------------------------

esp_err_t on_attribute(attribute::callback_type_t type, uint16_t ep, uint32_t cluster, uint32_t attr, esp_matter_attr_val_t *val, void *)
{
    if (type != attribute::PRE_UPDATE || ep < FIRST_BRIDGED || s_making) {
        return ESP_OK;
    }
    const bool power = cluster == OnOff::Id && attr == OnOff::Attributes::OnOff::Id;
    const bool level = cluster == LevelControl::Id && attr == LevelControl::Attributes::CurrentLevel::Id;
    const bool white = cluster == ColorControl::Id && attr == ColorControl::Attributes::ColorTemperatureMireds::Id;
    const bool x = cluster == ColorControl::Id && attr == ColorControl::Attributes::CurrentX::Id;
    const bool y = cluster == ColorControl::Id && attr == ColorControl::Attributes::CurrentY::Id;
    if (!power && !level && !white && !x && !y) {
        return ESP_OK;
    }
    home_who_t who;
    if (!home_who(ep, 0, 0, &who) || !who.there) {
        return ESP_FAIL;
    }
    zb_light_t want = {.on = -1, .dim = -1, .ct = -1, .hue = -1, .sat = -1, .x = -1, .y = -1};
    if (power) {
        want.on = val->val.b;
    } else if (level) {
        // Switched off, the SDK takes the brightness down and puts it back: of that
        // the lamp is told nothing, or it would be on again.
        bool on = false;
        OnOff::Attributes::OnOff::Get(ep, &on);
        if (!on || val->val.u8 == 0xFF) {
            return ESP_OK;
        }
        want.dim = val->val.u8 < 1 ? 1 : val->val.u8 > 254 ? 254 : val->val.u8;
    } else if (white) {
        want.ct = (int16_t)(val->val.u16 > 1000 ? 1000 : val->val.u16);
    } else {
        // One after the other; the other one is what it was.
        uint16_t cx = 0, cy = 0;
        ColorControl::Attributes::CurrentX::Get(ep, &cx);
        ColorControl::Attributes::CurrentY::Get(ep, &cy);
        want.x = x ? val->val.u16 : cx;
        want.y = y ? val->val.u16 : cy;
    }
    home_asks(ep, &want);
    return ESP_OK;
}

esp_err_t on_identify(identification::callback_type_t, uint16_t, uint8_t, uint8_t, void *)
{
    return ESP_OK;
}

// Somebody wants what the SDK takes for done already, and so it would do nothing. But
// what the bridge has of a lamp may be old, after a power cut or a lost message: one
// that is asked to be on gets that whatever it was.
esp_err_t on_command(const chip::app::ConcreteCommandPath &path, chip::TLV::TLVReader &in, void *)
{
    zb_light_t want = ZB_LIGHT_NOTHING;
    const uint16_t ep = path.mEndpointId;
    bool on = false;
    OnOff::Attributes::OnOff::Get(ep, &on);
    if (path.mClusterId == OnOff::Id) {
        want.on = path.mCommandId == OnOff::Commands::On::Id;
        if (want.on != on) {
            return ESP_OK; // on_attribute() hears of it
        }
    } else if (!on) {
        return ESP_OK;
    } else if (path.mClusterId == LevelControl::Id) {
        namespace C = LevelControl::Commands;
        C::MoveToLevel::DecodableType to;
        C::MoveToLevelWithOnOff::DecodableType with;
        chip::app::DataModel::Nullable<uint8_t> is;
        const bool both = path.mCommandId == C::MoveToLevelWithOnOff::Id;
        if ((both ? with.Decode(in) : to.Decode(in)) != CHIP_NO_ERROR) {
            return ESP_OK; // the SDK says so
        }
        const uint8_t level = both ? with.level : to.level;
        LevelControl::Attributes::CurrentLevel::Get(ep, is);
        if (is.IsNull() || is.Value() != level || level < 2 || level > 254) { // 1 with it is off
            return ESP_OK;
        }
        want.dim = level;
        want.on = both ? 1 : -1;
    } else {
        ColorControl::Commands::MoveToColorTemperature::DecodableType to;
        uint16_t is = 0;
        ColorControl::Attributes::ColorTemperatureMireds::Get(ep, &is);
        if (to.Decode(in) != CHIP_NO_ERROR || to.colorTemperatureMireds != is) {
            return ESP_OK;
        }
        want.ct = (int16_t)is;
    }
    home_asks(ep, &want);
    return ESP_OK;
}

void hear(endpoint_t *ep)
{
    static const struct {
        uint32_t cluster, command;
    } OF[] = {{OnOff::Id, OnOff::Commands::On::Id},
              {OnOff::Id, OnOff::Commands::Off::Id},
              {LevelControl::Id, LevelControl::Commands::MoveToLevel::Id},
              {LevelControl::Id, LevelControl::Commands::MoveToLevelWithOnOff::Id},
              {ColorControl::Id, ColorControl::Commands::MoveToColorTemperature::Id}};
    for (const auto &of : OF) {
        cluster_t *cluster = cluster::get(ep, of.cluster);
        command_t *command = cluster ? command::get(cluster, of.command, COMMAND_FLAG_ACCEPTED) : NULL;
        if (command) {
            command::set_user_callback(command, on_command);
        }
    }
}

void open_window()
{
    chip::CommissioningWindowManager &w = chip::Server::GetInstance().GetCommissioningWindowManager();
    if (!w.IsCommissioningWindowOpen() && w.OpenBasicCommissioningWindow(chip::System::Clock::Seconds32(WINDOW_S)) == CHIP_NO_ERROR) {
        ESP_LOGI(TAG, "Can be added for %d minutes", WINDOW_S / 60);
    }
}

void on_event(const ChipDeviceEvent *event, intptr_t)
{
    switch (event->Type) {
    case chip::DeviceLayer::DeviceEventType::kCommissioningComplete:
        ESP_LOGI(TAG, "Added to an app");
        break;
    case chip::DeviceLayer::DeviceEventType::kFabricRemoved:
        ESP_LOGI(TAG, "Removed from an app");
        if (!chip::Server::GetInstance().GetFabricTable().FabricCount()) {
            open_window();
        }
        break;
    case chip::DeviceLayer::DeviceEventType::kDnssdInitialized:
        nb_net_mdns_delegate();
        break;
    default:
        break;
    }
}

// ---- Endpoints; by the home task, with Matter's lock ----------------------------------------------

// The part whose endpoint has the name and the battery.
int top_of(const home_item_t *it, int i)
{
    if (zb_home_is_key(it->part[i].is.what)) {
        return i;
    }
    int k = 0;
    while (zb_home_is_key(it->part[k].is.what)) {
        k++;
    }
    return k;
}

void report(uint16_t ep, uint32_t cluster, uint32_t attr, esp_matter_attr_val_t v)
{
    attribute::report(ep, cluster, attr, &v);
}

// Of a cluster that keeps its value itself. It refuses only what isn't there.
void told(CHIP_ERROR err, uint16_t ep)
{
    if (err != CHIP_NO_ERROR) {
        ESP_LOGW(TAG, "Endpoint %u: %" CHIP_ERROR_FORMAT, ep, err.Format());
    }
}

chip::app::DataModel::Nullable<uint8_t> half_percent(int battery)
{
    return battery < 0 ? chip::app::DataModel::Nullable<uint8_t>() : MakeNullable<uint8_t>(battery * 2);
}

void add_battery(endpoint_t *ep, const home_item_t *it, int i)
{
    endpoint::power_source::config_t c;
    c.power_source.status = chip::to_underlying(PowerSource::PowerSourceStatusEnum::kActive);
    strcpy(c.power_source.description, "Battery");
    c.power_source.feature_flags = cluster::power_source::feature::battery::get_id();
    endpoint::power_source::add(ep, &c);
    cluster_t *cluster = cluster::get(ep, PowerSource::Id);
    if (cluster) {
        cluster::power_source::attribute::create_bat_percent_remaining(cluster, nullable<uint8_t>(), nullable<uint8_t>(0),
                                                                       nullable<uint8_t>(200));
    }
}

bool add_kind(endpoint_t *ep, const home_item_t *it, int i, own_t *own)
{
    const home_part_t *p = &it->part[i];
    esp_err_t err = ESP_FAIL;
    switch (p->is.what) {
    case HM_LAMP: {
        // None of them goes to a state of its own when the bridge starts.
        if (p->is.flags & HM_COLOUR) {
            endpoint::extended_color_light::config_t c;
            c.on_off_lighting.start_up_on_off = nullable<uint8_t>();
            c.level_control_lighting.start_up_current_level = nullable<uint8_t>();
            c.color_control_color_temperature.start_up_color_temperature_mireds = nullable<uint16_t>();
            c.color_control_color_temperature.color_temp_physical_min_mireds = CT_MIN;
            c.color_control_color_temperature.color_temp_physical_max_mireds = CT_MAX;
            c.color_control_color_temperature.couple_color_temp_to_level_min_mireds = CT_MIN;
            err = endpoint::extended_color_light::add(ep, &c);
        } else if (p->is.flags & HM_WHITE) {
            endpoint::color_temperature_light::config_t c;
            c.on_off_lighting.start_up_on_off = nullable<uint8_t>();
            c.level_control_lighting.start_up_current_level = nullable<uint8_t>();
            c.color_control.color_mode = c.color_control.enhanced_color_mode = 2;
            c.color_control_color_temperature.start_up_color_temperature_mireds = nullable<uint16_t>();
            c.color_control_color_temperature.color_temp_physical_min_mireds = CT_MIN;
            c.color_control_color_temperature.color_temp_physical_max_mireds = CT_MAX;
            c.color_control_color_temperature.couple_color_temp_to_level_min_mireds = CT_MIN;
            err = endpoint::color_temperature_light::add(ep, &c);
        } else {
            endpoint::dimmable_light::config_t c;
            c.on_off_lighting.start_up_on_off = nullable<uint8_t>();
            c.level_control_lighting.start_up_current_level = nullable<uint8_t>();
            err = endpoint::dimmable_light::add(ep, &c);
        }
        break;
    }
    // What a key of a wall switch leads to isn't known; an app lets somebody say
    // that one of these is a light.
    case HM_SWITCH:
    case HM_OUTLET: {
        endpoint::on_off_plug_in_unit::config_t c;
        c.on_off_lighting.start_up_on_off = nullable<uint8_t>();
        err = endpoint::on_off_plug_in_unit::add(ep, &c);
        break;
    }
    case HM_COVER: {
        own->cover[i] = new (std::nothrow) Cover(p->ep);
        if (!own->cover[i]) {
            return false;
        }
        endpoint::window_covering::config_t c;
        c.window_covering.delegate = own->cover[i];
        c.window_covering.config_status = chip::to_underlying(WindowCovering::ConfigStatus::kOperational) |
                                          chip::to_underlying(WindowCovering::ConfigStatus::kOnlineReserved) |
                                          chip::to_underlying(WindowCovering::ConfigStatus::kLiftPositionAware);
        c.window_covering.feature_flags = cluster::window_covering::feature::lift::get_id() |
                                          cluster::window_covering::feature::position_aware_lift::get_id();
        err = endpoint::window_covering::add(ep, &c);
        break;
    }
    case HM_BUTTON: {
        namespace f = cluster::switch_cluster::feature;
        endpoint::generic_switch::config_t c;
        c.switch_cluster.feature_flags = f::momentary_switch::get_id() | f::momentary_switch_release::get_id() |
                                         f::momentary_switch_long_press::get_id() | f::momentary_switch_multi_press::get_id();
        err = endpoint::generic_switch::add(ep, &c);
        cluster_t *about = cluster::get(ep, Descriptor::Id);
        if (err == ESP_OK && about) {
            uint8_t number = 0;
            for (int k = 0; k <= i; k++) {
                number += it->part[k].is.what == HM_BUTTON;
            }
            // Which of the remote's buttons it is, by the common numbers.
            chip::app::DataModel::Provider::SemanticTag tag = {};
            tag.namespaceID = 0x07;
            tag.tag = number;
            cluster::descriptor::feature::tag_list::add(about);
            endpoint::set_semantic_tags(ep, &tag, 1);
        }
        break;
    }
    case HM_CONTACT: {
        endpoint::contact_sensor::config_t c;
        err = endpoint::contact_sensor::add(ep, &c);
        break;
    }
    case HM_MOTION:
    case HM_VIBRATION: {
        endpoint::occupancy_sensor::config_t c;
        c.occupancy_sensing.feature_flags = cluster::occupancy_sensing::feature::passive_infrared::get_id();
        err = endpoint::occupancy_sensor::add(ep, &c);
        break;
    }
    case HM_LEAK: {
        endpoint::water_leak_detector::config_t c;
        err = endpoint::water_leak_detector::add(ep, &c);
        break;
    }
    case HM_SMOKE:
    case HM_CO: {
        endpoint::smoke_co_alarm::config_t c;
        c.smoke_co_alarm.feature_flags = p->is.what == HM_SMOKE ? cluster::smoke_co_alarm::feature::smoke_alarm::get_id()
                                                                : cluster::smoke_co_alarm::feature::co_alarm::get_id();
        err = endpoint::smoke_co_alarm::add(ep, &c);
        break;
    }
    case HM_TEMPERATURE: {
        endpoint::temperature_sensor::config_t c;
        err = endpoint::temperature_sensor::add(ep, &c);
        break;
    }
    case HM_HUMIDITY: {
        endpoint::humidity_sensor::config_t c;
        err = endpoint::humidity_sensor::add(ep, &c);
        break;
    }
    case HM_LUX: {
        endpoint::light_sensor::config_t c;
        err = endpoint::light_sensor::add(ep, &c);
        break;
    }
    case HM_PRESSURE: {
        endpoint::pressure_sensor::config_t c;
        err = endpoint::pressure_sensor::add(ep, &c);
        break;
    }
    default:
        break;
    }
    return err == ESP_OK;
}

bool create(const home_item_t *it, const nb_bridge_home_t *d, int i, own_t *own)
{
    const home_part_t *p = &it->part[i];
    const int top = top_of(it, i);
    endpoint_t *above = s_holder, *ep;
    if (p->ep < FIRST_BRIDGED) {
        return false;
    }
    if (top == i) {
        endpoint::bridged_node::config_t c;
        snprintf(c.bridged_device_basic_information.unique_id, sizeof(c.bridged_device_basic_information.unique_id), "%s-%u-%u",
                 it->ieee, p->is.ep, p->is.what);
        c.bridged_device_basic_information.reachable = it->there;
        ep = endpoint::bridged_node::resume(s_node, &c, ENDPOINT_FLAG_DESTROYABLE | ENDPOINT_FLAG_BRIDGE, p->ep, NULL);
        cluster_t *info = ep ? cluster::get(ep, BridgedDeviceBasicInformation::Id) : NULL;
        if (!info) {
            return false;
        }
        namespace attrs = cluster::bridged_device_basic_information::attribute;
        char name[33], text[33];
        home_part_name(d, p->of, name, sizeof(name));
        attrs::create_node_label(info, name, strlen(name));
        home_cut(text, sizeof(text), d->manuf);
        attrs::create_vendor_name(info, text, strlen(text));
        home_cut(text, sizeof(text), d->model);
        attrs::create_product_name(info, text, strlen(text));
        strcpy(text, it->ieee);
        attrs::create_serial_number(info, text, strlen(text));
        if (it->battery != -2) {
            add_battery(ep, it, i);
        }
    } else {
        ep = endpoint::resume(s_node, ENDPOINT_FLAG_DESTROYABLE | ENDPOINT_FLAG_BRIDGE, p->ep, NULL);
        cluster::descriptor::config_t c;
        if (!ep || !cluster::descriptor::create(ep, &c, CLUSTER_FLAG_SERVER)) {
            return false;
        }
        above = endpoint::get(s_node, it->part[top].ep);
    }
    if (!above || !add_kind(ep, it, i, own)) {
        return false;
    }
    hear(ep);
    endpoint::set_parent_endpoint(ep, above);
    if (endpoint::enable(ep) != ESP_OK) {
        return false;
    }
    if (top == i && it->battery != -2) {
        chip::EndpointId of[ZB_HOME_PARTS];
        size_t n = 0;
        for (int k = 0; k < it->n; k++) {
            if (top_of(it, k) == i) {
                of[n++] = it->part[k].ep;
            }
        }
        told(PowerSourceServer::Instance().SetEndpointList(p->ep, chip::Span<chip::EndpointId>(of, n)), p->ep);
    }
    return true;
}

void destroy(const home_item_t *it, int i, own_t *own)
{
    endpoint_t *ep = endpoint::get(s_node, it->part[i].ep);
    if (ep) {
        endpoint::destroy(s_node, ep);
    }
    delete own->cover[i];
    own->cover[i] = NULL;
}

bool same_is(const home_part_t *a, const home_part_t *b)
{
    return a->ep == b->ep && !memcmp(&a->is, &b->is, sizeof(a->is));
}

// The readings of a device hang together, so they are all kept or none.
bool same_readings(const home_item_t *a, const home_item_t *b)
{
    int i = 0, k = 0;
    for (;; i++, k++) {
        while (i < a->n && zb_home_is_key(a->part[i].is.what)) {
            i++;
        }
        while (k < b->n && zb_home_is_key(b->part[k].is.what)) {
            k++;
        }
        if (i == a->n || k == b->n) {
            return i == a->n && k == b->n;
        }
        if (!same_is(&a->part[i], &b->part[k])) {
            return false;
        }
    }
}

void mt_words(home_item_t *it, const nb_bridge_home_t *d)
{
    namespace Attr = BridgedDeviceBasicInformation::Attributes;
    Lock lock(portMAX_DELAY);
    for (int i = 0; i < it->n; i++) {
        if (top_of(it, i) != i) {
            continue;
        }
        char name[33], maker[33], model[33];
        home_part_name(d, it->part[i].of, name, sizeof(name));
        home_cut(maker, sizeof(maker), d->manuf);
        home_cut(model, sizeof(model), d->model);
        report(it->part[i].ep, BridgedDeviceBasicInformation::Id, Attr::NodeLabel::Id, esp_matter_char_str(name, strlen(name)));
        report(it->part[i].ep, BridgedDeviceBasicInformation::Id, Attr::VendorName::Id, esp_matter_char_str(maker, strlen(maker)));
        report(it->part[i].ep, BridgedDeviceBasicInformation::Id, Attr::ProductName::Id, esp_matter_char_str(model, strlen(model)));
    }
}

void mt_reach(home_item_t *it);

bool mt_add(home_item_t *it, const nb_bridge_home_t *d, home_item_t *old)
{
    own_t *own = static_cast<own_t *>(home_alloc(sizeof(own_t)));
    if (!own) {
        return false;
    }
    bool kept[ZB_HOME_PARTS] = {}, ok = true;
    Lock lock(portMAX_DELAY);
    s_making = true;
    if (old) {
        own_t *was = static_cast<own_t *>(old->own);
        const bool battery = (old->battery == -2) == (it->battery == -2), readings = battery && same_readings(old, it);
        for (int i = old->n - 1; i >= 0; i--) {
            int k = battery && (readings || zb_home_is_key(old->part[i].is.what)) ? it->n - 1 : -1;
            while (k >= 0 && !same_is(&old->part[i], &it->part[k])) {
                k--;
            }
            if (k >= 0) {
                kept[k] = true;
                own->cover[k] = was->cover[i];
                was->cover[i] = NULL;
            } else {
                destroy(old, i, was);
            }
        }
    }
    // What the others hang on has to be there first, and it is the first of them.
    for (int i = 0; ok && i < it->n; i++) {
        ok = kept[i] || create(it, d, i, own);
    }
    if (!ok) {
        // None rather than half of it. The old one has nothing left below it then, and
        // is made anew with the next try.
        for (int i = it->n - 1; i >= 0; i--) {
            destroy(it, i, own);
        }
        s_making = false;
        free(own);
        return false;
    }
    it->own = own;
    mt_words(it, d);
    mt_reach(it);
    s_making = false;
    if (old) {
        free(old->own);
        old->own = NULL;
    }
    return true;
}

void mt_drop(home_item_t *it)
{
    own_t *own = static_cast<own_t *>(it->own);
    Lock lock(portMAX_DELAY);
    for (int i = it->n - 1; i >= 0; i--) {
        destroy(it, i, own);
    }
    free(own);
    it->own = NULL;
}

// ---- What the devices say -----------------------------------------------------------------------------

double within(double v, double least, double most)
{
    return v >= least ? v <= most ? v : most : least; // and least for what is no number
}

void light(uint16_t ep, const home_part_t *p)
{
    namespace Attr = ColorControl::Attributes;
    const zb_home_state_t *is = &p->state;
    report(ep, OnOff::Id, OnOff::Attributes::OnOff::Id, esp_matter_bool(is->on));
    if (is->dim) {
        report(ep, LevelControl::Id, LevelControl::Attributes::CurrentLevel::Id, esp_matter_nullable_uint8(nullable<uint8_t>(is->dim)));
    }
    if (!(p->is.flags & HM_WHITE)) {
        return;
    }
    uint16_t x = is->x, y = is->y;
    const bool colour = (p->is.flags & HM_COLOUR) && is->mode != 2;
    if (is->mode == 2 && is->ct) {
        report(ep, ColorControl::Id, Attr::ColorTemperatureMireds::Id, esp_matter_uint16((uint16_t)within(is->ct, CT_MIN, CT_MAX)));
    } else if (colour) {
        if (is->mode == 0 || !x || !y) {
            zb_home_hs_to_xy(is->hue, is->sat, &x, &y);
        }
        report(ep, ColorControl::Id, Attr::CurrentX::Id, esp_matter_uint16(x));
        report(ep, ColorControl::Id, Attr::CurrentY::Id, esp_matter_uint16(y));
    } else {
        return;
    }
    report(ep, ColorControl::Id, Attr::ColorMode::Id, esp_matter_enum8(colour ? 1 : 2));
    report(ep, ColorControl::Id, Attr::EnhancedColorMode::Id, esp_matter_enum8(colour ? 1 : 2));
}

void cover(uint16_t ep, const home_part_t *p)
{
    namespace Attr = WindowCovering::Attributes;
    const int at = (int)within(roundf(p->state.value), 0, 100);
    const bool moves = p->held && p->open >= 0 && p->open != at;
    const uint16_t is = (uint16_t)((100 - at) * 100), to = moves ? (uint16_t)((100 - p->open) * 100) : is;
    const uint8_t way = !moves ? 0 : p->open > at ? 1 : 2; // of both the whole and the lift
    report(ep, WindowCovering::Id, Attr::CurrentPositionLiftPercent100ths::Id, esp_matter_nullable_uint16(nullable<uint16_t>(is)));
    report(ep, WindowCovering::Id, Attr::CurrentPositionLiftPercentage::Id, esp_matter_nullable_uint8(nullable<uint8_t>(100 - at)));
    report(ep, WindowCovering::Id, Attr::TargetPositionLiftPercent100ths::Id, esp_matter_nullable_uint16(nullable<uint16_t>(to)));
    report(ep, WindowCovering::Id, Attr::OperationalStatus::Id, esp_matter_bitmap8(way | way << 2));
}

// The SDK keeps this one to itself, but it is in its list.
void alarm(uint16_t ep, const home_part_t *p)
{
    using Shown = SmokeCoAlarm::ExpressedStateEnum;
    static const std::array<Shown, SmokeCoAlarmCluster::kPriorityOrderLength> ORDER = {
        Shown::kSmokeAlarm, Shown::kInterconnectSmoke, Shown::kCOAlarm, Shown::kInterconnectCO, Shown::kInoperative,
        Shown::kHardwareFault, Shown::kTesting, Shown::kEndOfService, Shown::kBatteryAlert};
    SmokeCoAlarmCluster *c = static_cast<SmokeCoAlarmCluster *>(
        data_model::provider::get_instance().registry().Get(chip::app::ConcreteClusterPath(ep, SmokeCoAlarm::Id)));
    if (!c) {
        return;
    }
    const SmokeCoAlarm::AlarmStateEnum to = p->state.on ? SmokeCoAlarm::AlarmStateEnum::kCritical : SmokeCoAlarm::AlarmStateEnum::kNormal;
    if (p->is.what == HM_SMOKE) {
        c->SetSmokeState(to);
    } else {
        c->SetCOState(to);
    }
    c->SetExpressedStateByPriority(ORDER);
}

void mt_state(home_item_t *it, int i)
{
    const home_part_t *p = &it->part[i];
    const zb_home_state_t *is = &p->state;
    const uint16_t ep = p->ep;
    Lock lock(portMAX_DELAY); // commands come with it as well
    if (home_held(p)) {
        return;
    }
    switch (p->is.what) {
    case HM_LAMP:
        light(ep, p);
        break;
    case HM_SWITCH:
    case HM_OUTLET:
        report(ep, OnOff::Id, OnOff::Attributes::OnOff::Id, esp_matter_bool(is->on));
        break;
    case HM_COVER:
        cover(ep, p);
        break;
    case HM_CONTACT:
    case HM_LEAK: {
        BooleanStateCluster *c = BooleanState::FindClusterOnEndpoint(ep);
        if (c) {
            c->SetStateValue(p->is.what == HM_LEAK ? is->on : !is->on); // of a door: that it is shut
        }
        break;
    }
    case HM_MOTION:
    case HM_VIBRATION: {
        OccupancySensingCluster *c = OccupancySensing::FindClusterOnEndpoint(ep);
        if (c) {
            c->SetOccupancy(is->on);
        }
        break;
    }
    case HM_SMOKE:
    case HM_CO:
        alarm(ep, p);
        break;
    case HM_TEMPERATURE:
        told(TemperatureMeasurement::SetMeasuredValue(ep, MakeNullable((int16_t)lround(within(is->value, -273.15, 327.67) * 100))), ep);
        break;
    case HM_HUMIDITY:
        told(RelativeHumidityMeasurement::SetMeasuredValue(ep, MakeNullable((uint16_t)lround(within(is->value, 0, 100) * 100))), ep);
        break;
    case HM_LUX:
        told(IlluminanceMeasurement::SetMeasuredValue(
                 ep, MakeNullable((uint16_t)(is->value < 1 ? 0 : lround(10000 * log10(within(is->value, 1, 3000000))) + 1))), ep);
        break;
    case HM_PRESSURE:
        told(PressureMeasurement::SetMeasuredValue(ep, MakeNullable((int16_t)lround(within(is->value, 0, 3000)))), ep);
        break;
    default:
        break;
    }
}

void mt_reach(home_item_t *it)
{
    Lock lock(portMAX_DELAY);
    for (int i = 0; i < it->n; i++) {
        const uint16_t ep = it->part[i].ep;
        if (top_of(it, i) != i) {
            continue;
        }
        esp_matter_attr_val_t was = esp_matter_bool(false);
        namespace Info = BridgedDeviceBasicInformation;
        const bool other = attribute::get_val(ep, Info::Id, Info::Attributes::Reachable::Id, &was) != ESP_OK || was.val.b != it->there;
        if (other) {
            report(ep, Info::Id, Info::Attributes::Reachable::Id, esp_matter_bool(it->there));
            Info::Events::ReachableChanged::Type event;
            event.reachableNewValue = it->there;
            chip::EventNumber number;
            told(chip::app::LogEvent(event, ep, number), ep);
        }
        if (it->battery >= 0) {
            namespace Attr = PowerSource::Attributes;
            const uint8_t charge = it->battery <= BATTERY_EMPTY ? 2 : it->battery <= BATTERY_LOW ? 1 : 0;
            report(ep, PowerSource::Id, Attr::BatPercentRemaining::Id,
                   esp_matter_nullable_uint8(nullable<uint8_t>((uint8_t)(it->battery * 2))));
            report(ep, PowerSource::Id, Attr::BatChargeLevel::Id, esp_matter_enum8(charge));
        }
    }
}

// A remote says what was done once it is over, so all of it is told in one go.
void mt_press(home_item_t *it, int i, int press)
{
    Lock lock(portMAX_DELAY);
    const uint16_t ep = it->part[i].ep;
    SwitchCluster *c = Switch::FindClusterOnEndpoint(ep);
    if (!c) {
        return;
    }
    told(c->SetCurrentPosition(1), ep);
    c->OnInitialPress(1);
    if (press == 2) {
        c->OnLongPress(1);
        told(c->SetCurrentPosition(0), ep);
        c->OnLongRelease(1);
        return;
    }
    told(c->SetCurrentPosition(0), ep);
    c->OnShortRelease(1);
    if (press == 1) {
        told(c->SetCurrentPosition(1), ep);
        c->OnInitialPress(1);
        c->OnMultiPressOngoing(1, 2);
        told(c->SetCurrentPosition(0), ep);
        c->OnShortRelease(1);
    }
    c->OnMultiPressComplete(1, press == 1 ? 2 : 1);
}

// ---- The bridge ------------------------------------------------------------------------------------------

// The numbers are ours (home_list.h). The SDK brings back an endpoint only below the
// number it has counted to itself, so it is told that it was there already.
bool counted()
{
    nvs_handle_t h;
    if (nvs_open("esp_matter_kvs", NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    uint16_t is = 0;
    bool ok = nvs_get_u16(h, "min_uu_ep_id", &is) == ESP_OK && is > HOME_LAST;
    if (!ok) {
        ok = nvs_set_u16(h, "min_uu_ep_id", HOME_LAST + 1) == ESP_OK && nvs_commit(h) == ESP_OK;
    }
    nvs_close(h);
    return ok;
}

// ---- The network, which isn't Matter's ---------------------------------------------------

// An app that pairs the bridge asks for a network and would give it one. It is told of
// a cable that is plugged in already, so that it has nothing to do with that.
class Network final : public chip::DeviceLayer::NetworkCommissioning::EthernetDriver {
public:
    uint8_t GetMaxNetworks() override { return 1; }
    chip::DeviceLayer::NetworkCommissioning::NetworkIterator *GetNetworks() override { return chip::Platform::New<One>(); }

private:
    class One final : public chip::DeviceLayer::NetworkCommissioning::NetworkIterator {
    public:
        size_t Count() override { return 1; }
        bool Next(chip::DeviceLayer::NetworkCommissioning::Network &n) override
        {
            static const char name[] = "home";
            if (m_told) {
                return false;
            }
            m_told = true;
            n.networkIDLen = sizeof(name) - 1;
            memcpy(n.networkID, name, n.networkIDLen);
            n.connected = true;
            return true;
        }
        void Release() override { chip::Platform::Delete(this); }

    private:
        bool m_told = false;
    };
};

class Breadcrumb final : public BreadCrumbTracker {
    void SetBreadCrumb(uint64_t v) override { GeneralCommissioning::Instance()->SetBreadCrumb(v); }
};

chip::app::LazyRegisteredServerCluster<NetworkCommissioningCluster> s_network;

void network_up(chip::EndpointId ep)
{
    static Network driver;
    static Breadcrumb breadcrumb;
    if (!s_network.IsConstructed()) {
        s_network.Create(ep, &driver, NetworkCommissioningCluster::Context{
            .breadcrumbTracker = breadcrumb,
            .failSafeContext = chip::Server::GetInstance().GetFailSafeContext(),
            .platformManager = chip::DeviceLayer::PlatformMgr(),
            .deviceControlServer = chip::DeviceLayer::DeviceControlServer::DeviceControlSvr(),
        });
    }
    told(s_network.Cluster().Init(), ep);
    told(data_model::provider::get_instance().registry().Register(s_network.Registration()), ep);
}

void network_down(chip::EndpointId ep, chip::app::ClusterShutdownType how)
{
    told(data_model::provider::get_instance().registry().Unregister(&s_network.Cluster(), how), ep);
    s_network.Cluster().Deinit();
}

// It goes with Matter's lock held until the devices are there (mt_open()).
const char *mt_start()
{
    static Bridge bridge;
    if (!counted() || !load_codes()) {
        return "storage";
    }
    // Of every attribute that is told, every command, and of every router's advertisement.
    esp_log_level_set("esp_matter_attribute", ESP_LOG_WARN);
    esp_log_level_set("esp_matter_command", ESP_LOG_WARN);
    esp_log_level_set("ROUTE_HOOK", ESP_LOG_WARN);
    home_cut(nb_matter_device_name, sizeof(nb_matter_device_name), nb_net_display_name());
    set_custom_commissionable_data_provider(&s_codes);
    set_custom_device_instance_info_provider(&bridge);
    chip::app::SetAttributePersistenceProvider(&s_kept);
    node::config_t node_config;
    endpoint::aggregator::config_t holder_config;
    s_node = node::create(&node_config, on_attribute, on_identify);
    s_holder = s_node ? endpoint::aggregator::create(s_node, &holder_config, ENDPOINT_FLAG_NONE, NULL) : NULL;
    cluster_t *network = s_node ? cluster::get(endpoint::get(s_node, 0), NetworkCommissioning::Id) : NULL;
    if (!s_holder || !network) {
        return "memory";
    }
    cluster::set_init_and_shutdown_callbacks(network, network_up, network_down);
    chip::Inet::UDPEndPointImpl::SetQueueFilter(&s_waiting);
    if (esp_matter::start(on_event) != ESP_OK) {
        return "start";
    }
    chip::DeviceLayer::PlatformMgr().LockChipStack();
    return NULL;
}

// What the SDK does when the bridge has another address, it did from what is wrapped
// away here. The apps are told of the new one as before.
void on_address(void *, esp_event_base_t, int32_t id, void *)
{
    if (id == IP_EVENT_STA_GOT_IP || id == IP_EVENT_GOT_IP6) {
        chip::DeviceLayer::ChipDeviceEvent event;
        event.Type = chip::DeviceLayer::DeviceEventType::kInterfaceIpAddressChanged;
        event.InterfaceIpAddressChanged.Type =
            id == IP_EVENT_GOT_IP6 ? chip::DeviceLayer::InterfaceIpChangeType::kIpV6_Assigned : chip::DeviceLayer::InterfaceIpChangeType::kIpV4_Assigned;
        told(chip::DeviceLayer::PlatformMgr().PostEvent(&event), 0);
    }
}

const char *mt_open()
{
    chip::DeviceLayer::PlatformMgr().UnlockChipStack();
    esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_address, NULL);
    nb_net_mdns_delegate();
    return NULL;
}

// Apple's app adds a bridge twice, for the home and for the phone's own list of
// accessories: the second doesn't count beside the first.
constexpr uint16_t kApple = 0x1349, kAppleKeychain = 0x1384;

uint16_t vendor_of(const chip::FabricInfo &f)
{
    return static_cast<uint16_t>(f.GetVendorId());
}

int apps(const chip::FabricTable &table)
{
    bool apple = false;
    int n = 0;
    for (const chip::FabricInfo &f : table) {
        apple |= vendor_of(f) == kApple;
    }
    for (const chip::FabricInfo &f : table) {
        n += !apple || vendor_of(f) != kAppleKeychain;
    }
    return n;
}

int mt_paired()
{
    Lock lock(portMAX_DELAY);
    return apps(chip::Server::GetInstance().GetFabricTable());
}

// Whoever sees the code can use it, so it can be added for as long as a page shows
// the code, which asks again and again, and a quarter of an hour longer.
void mt_pairing(cJSON *o)
{
    const chip::RendezvousInformationFlags flags(chip::RendezvousInformationFlag::kOnNetwork);
    char code[24] = "", qr[48] = "", shown[16];
    Lock lock(portMAX_DELAY);
    open_window();
    chip::MutableCharSpan c(code, sizeof(code) - 1), q(qr, sizeof(qr) - 1);
    code[GetManualPairingCode(c, flags) == CHIP_NO_ERROR ? c.size() : 0] = 0;
    qr[GetQRCode(q, flags) == CHIP_NO_ERROR ? q.size() : 0] = 0;
    if (strlen(code) == 11) {
        snprintf(shown, sizeof(shown), "%.4s-%.3s-%.4s", code, code + 4, code + 7);
        cJSON_AddStringToObject(o, "code", shown);
    }
    cJSON_AddStringToObject(o, "uri", qr);
    cJSON *list = cJSON_AddArrayToObject(o, "apps");
    for (const chip::FabricInfo &f : chip::Server::GetInstance().GetFabricTable()) {
        cJSON *a = cJSON_CreateObject();
        const chip::CharSpan label = f.GetFabricLabel();
        char text[33];
        const size_t n = label.size() < sizeof(text) ? label.size() : sizeof(text) - 1;
        memcpy(text, label.data(), n);
        text[n] = 0;
        cJSON_AddNumberToObject(a, "id", f.GetFabricIndex());
        cJSON_AddNumberToObject(a, "vendor", vendor_of(f));
        cJSON_AddStringToObject(a, "name", text);
        cJSON_AddItemToArray(list, a);
    }
}

// As if the app had removed it. Below 0: all of them.
const char *mt_unpair(int id, int *removed, bool *)
{
    Lock lock(portMAX_DELAY);
    chip::Server &server = chip::Server::GetInstance();
    chip::FabricTable &table = server.GetFabricTable();
    chip::FabricIndex index[CHIP_CONFIG_MAX_FABRICS];
    int n = 0;
    for (const chip::FabricInfo &f : table) {
        if (n < CHIP_CONFIG_MAX_FABRICS && (id < 0 || f.GetFabricIndex() == id)) {
            index[n++] = f.GetFabricIndex();
        }
    }
    for (int i = 0; i < n; i++) {
        if (table.Delete(index[i]) == CHIP_NO_ERROR) {
            server.GetSecureSessionManager().ExpireAllSessionsForFabric(index[i]);
            ++*removed;
        }
    }
    return id >= 0 && !n ? "not_found" : *removed < n ? "storage" : NULL;
}

} // namespace

extern "C" const home_app_t home_matter = {
    .id = "matter",
    .app = ZB_MATTER,
    .max = MAX_PARTS,
    .each = true,
    .start = mt_start,
    .open = mt_open,
    .add = mt_add,
    .drop = mt_drop,
    .words = mt_words,
    .state = mt_state,
    .reach = mt_reach,
    .press = mt_press,
    .settle = NULL,
    .tick = NULL,
    .pairing = mt_pairing,
    .paired = mt_paired,
    .unpair = mt_unpair,
};

#endif
