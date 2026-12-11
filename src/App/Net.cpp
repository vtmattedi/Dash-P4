#include "Net.h"
#include "Diag.h"

#include "Prefs.h"

#include <atomic>
#include <map>
#include <mutex>
#include <vector>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "net";

namespace
{
constexpr size_t kMaxListeners = 8;

std::atomic<uint32_t> g_oversize{0}, g_bytes{0}, g_connects{0};
std::atomic<bool> g_trace{false};

NetMessageFn g_messageListeners[kMaxListeners];
NetStatusFn g_statusListeners[kMaxListeners];
NetConnectedFn g_connectedListeners[kMaxListeners];

// Subscription table: filter -> reference count. The library keeps the filters
// themselves and reinstalls them on every (re)connect; this only counts users.
std::mutex g_subMutex;
std::map<std::string, int> g_subscriptions;

// Global filters (outside the NightMare namespace) are counted apart from namespaced ones.
std::string subscriptionKey(const std::string &filter, bool global) { return global ? std::string("global:") + filter : filter; }

template <typename Fn>
bool addListener(Fn (&table)[kMaxListeners], Fn fn)
{
    for (size_t i = 0; i < kMaxListeners; ++i)
    {
        if (table[i] == fn)
        {
            return true;
        }
    }
    for (size_t i = 0; i < kMaxListeners; ++i)
    {
        if (table[i] == nullptr)
        {
            table[i] = fn;
            return true;
        }
    }
    return false;
}

// The library queues these (NM_MESSAGE_QUEUE_DEPTH) and Net_drain() runs them
// on the LVGL task through NightMare::DeliverEvents().
void onLibraryMessage(const NightMare::ReceivedMessage &received)
{
    if (received.length > NET_MAX_PAYLOAD)
    {
        g_oversize.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    g_bytes.fetch_add(static_cast<uint32_t>(received.length), std::memory_order_relaxed);
    const NetMessage message{received.topic, received.payload, static_cast<uint32_t>(received.length),
                             received.retained, static_cast<uint32_t>(esp_timer_get_time() / 1000)};
    if (g_trace.load(std::memory_order_relaxed))
    {
        ESP_LOGI(TAG, "%s%s (%u B)", message.retained ? "R " : "  ", message.topic, (unsigned)message.length);
    }
    for (NetMessageFn fn : g_messageListeners)
    {
        if (fn)
        {
            fn(message);
        }
    }
}

void onLibraryStatus(const NightMare::NetworkStatusEvent &event)
{
    ESP_LOGI(TAG, "layer %s: %s -> %s", NightMare::NetworkLayerName(event.layer),
             NightMare::ConnectivityStateName(event.previous), NightMare::ConnectivityStateName(event.state));
    const NetStatus status{event.layer, event.state, event.previous, event.up};
    for (NetStatusFn fn : g_statusListeners)
    {
        if (fn)
        {
            fn(status);
        }
    }
}

// Every (re)connect of the transport, after the library reinstalled the filters.
void onLibraryConnected()
{
    g_connects.fetch_add(1, std::memory_order_relaxed);
    for (NetConnectedFn fn : g_connectedListeners)
    {
        if (fn)
        {
            fn();
        }
    }
}
} // namespace

bool Net_onMessage(NetMessageFn fn) { return addListener(g_messageListeners, fn); }
bool Net_onStatus(NetStatusFn fn) { return addListener(g_statusListeners, fn); }
bool Net_onConnected(NetConnectedFn fn) { return addListener(g_connectedListeners, fn); }

namespace
{
// Where the app's own namespaced filters live (see Net.h, "Which link carries what"). Guarded by g_subMutex.
bool g_observeOnMqtt = false;

void installFilter(const std::string &filter, bool global, bool onMqtt)
{
    // Kept by the library: installed now if the connection is up, and on every reconnect.
    if (global)
        NightMare::SubscribeGlobal(filter.c_str());
    else if (onMqtt)
        NightMare::SubscribeOn(NightMare::ConnectionType::MQTT, filter.c_str());
    else
        NightMare::Subscribe(filter.c_str());
}

void removeFilter(const std::string &filter, bool global, bool onMqtt)
{
    if (global)
        NightMare::UnsubscribeGlobal(filter.c_str());
    else if (onMqtt)
        NightMare::UnsubscribeOn(NightMare::ConnectionType::MQTT, filter.c_str());
    else
        NightMare::Unsubscribe(filter.c_str());
}

const char *const kGlobalPrefix = "global:";

// Move every namespaced app filter to MQTT (onMqtt) or back to the transport.
void placeObserveFilters(bool onMqtt)
{
    std::vector<std::string> filters;
    {
        std::lock_guard<std::mutex> lock(g_subMutex);
        if (g_observeOnMqtt == onMqtt)
        {
            return;
        }
        g_observeOnMqtt = onMqtt;
        for (const auto &entry : g_subscriptions)
        {
            if (entry.first.rfind(kGlobalPrefix, 0) != 0)
            {
                filters.push_back(entry.first);
            }
        }
    }
    for (const std::string &filter : filters)
    {
        removeFilter(filter, false, !onMqtt);
        installFilter(filter, false, onMqtt);
    }
    ESP_LOGI(TAG, "app filters (%u) now on %s", (unsigned)filters.size(), onMqtt ? "MQTT" : "the transport");
}
} // namespace

void Net_subscribe(const std::string &filter, bool global)
{
    if (filter.empty())
    {
        return;
    }
    bool first, onMqtt;
    {
        std::lock_guard<std::mutex> lock(g_subMutex);
        first = (g_subscriptions[subscriptionKey(filter, global)]++ == 0);
        onMqtt = g_observeOnMqtt;
    }
    if (first)
    {
        installFilter(filter, global, onMqtt);
    }
}

void Net_unsubscribe(const std::string &filter, bool global)
{
    bool last = false, onMqtt;
    {
        std::lock_guard<std::mutex> lock(g_subMutex);
        onMqtt = g_observeOnMqtt;
        auto it = g_subscriptions.find(subscriptionKey(filter, global));
        if (it == g_subscriptions.end())
        {
            return;
        }
        if (--it->second <= 0)
        {
            g_subscriptions.erase(it);
            last = true;
        }
    }
    if (last)
    {
        removeFilter(filter, global, onMqtt);
    }
}

bool Net_observeOnMqtt()
{
    std::lock_guard<std::mutex> lock(g_subMutex);
    return g_observeOnMqtt;
}

bool Net_publish(const std::string &topic, const std::string &payload, bool retained)
{
    return NightMare::PublishText(topic, payload, retained);
}

bool Net_publishBytes(const std::string &topic, const uint8_t *payload, size_t length, bool retained)
{
    return NightMare::Publish(topic.c_str(), payload, length, retained);
}

void Net_begin()
{
    // What the panel watches, kept by the library for every (re)connect:
    //   +/status                   who is out there, and whether it is up (retained)
    //   +/info                     boot-scoped device description (retained)
    //   +/telemetry/system|network runtime health (retained)
    //   +/manifest/msgpack         what each device exposes (retained)
    //   +/resource/+/state         every Value's current state (retained)
    //   +/gateway/network|clients  a gateway's radio, uplinks and ESP-NOW clients (retained; the drawer shows them)
    //   Control/forecast           the weather, answered by the backend
    // Per-device extras (events, console replies, raw tail) are subscribed on demand.
    for (const char *filter : {"+/status", "+/info", "+/telemetry/system", "+/telemetry/network", "+/manifest/msgpack",
                               "+/resource/+/state", "+/gateway/network", "+/gateway/clients", "Control/forecast"})
    {
        Net_subscribe(filter);
    }

    NightMare::OnMessage(onLibraryMessage);
    NightMare::OnConnect(onLibraryConnected);
    NightMare::OnNetworkStatus(onLibraryStatus);
}

void Net_drain(uint32_t budgetMs)
{
    NightMare::DeliverEvents(budgetMs);
}

namespace
{
std::atomic<bool> g_applying{false};
std::atomic<bool> g_applyAgain{false};

void applyNow()
{
    Diag_mark("network apply");
    const Prefs &prefs = Prefs_get();

    // The Wi-Fi station is core: always up. MQTT and ESP-NOW are independent switches. Only one carries traffic at a time (ESP-NOW
    // while the gateway session is up, MQTT otherwise), so with both on the broker topics (Stackport, weather) keep arriving
    // if the gateway is lost.
    const bool wantEspNow = prefs.espNowOn;
    const bool wantMqtt = prefs.mqttOn;

    if (!wantMqtt && NightMare::Mqtt_enabled())
    {
        NightMare::Mqtt_disable();
    }
    if (!NightMare::WiFiIP_enabled() && !NightMare::WiFiBegin())
    {
        ESP_LOGE(TAG, "Wi-Fi station did not start");
    }
#if NM_NETWORK_ESPNOW
    if (!wantEspNow && NightMare::EspNow_enabled())
    {
        NightMare::EspNow_disable();
    }
    if (wantEspNow && !NightMare::EspNow_enabled() && !NightMare::EspNow_enable())
    {
        ESP_LOGE(TAG, "ESP-NOW did not start");
    }
#endif
    if (wantMqtt && !NightMare::Mqtt_enabled())
    {
        // The library's saved profile (REMOTE unless changed with NETWORK MQTT ENABLE LOCAL).
        if (!NightMare::Mqtt_enable())
        {
            ESP_LOGE(TAG, "MQTT did not start");
        }
    }
    // ESP-NOW carries NMNW (the framework: this panel's resources and the ones it binds, its console, time, presence) and
    // MQTT the rest. The app's own namespaced filters -- the Explorer's view of the whole network, MQTTP replies, the
    // forecast -- are observation, not this panel's NMNW traffic: with MQTT on they ride MQTT, which keeps them out of
    // the gateway's 32 ESP-NOW subscriptions per session and off the 240-byte radio frames. With MQTT off they follow
    // the transport. Stackport's global topics are MQTT-only anyway.
    placeObserveFilters(wantMqtt && wantEspNow);
    if (wantEspNow)
    {
        NightMare::SelectConnection(NightMare::ConnectionType::ESP_NOW); // preferred; MQTT is the fallback when it is also on
    }
    else if (wantMqtt)
    {
        NightMare::SelectConnection(NightMare::ConnectionType::MQTT);
    }
}

// Switching transports talks to the C6 (RPC round trips, each able to wait seconds) and starts or stops tasks, so from the
// UI it runs on its own short-lived task: the LVGL task keeps drawing. A change made while it runs is applied after.
void applyTask(void *)
{
    do
    {
        g_applyAgain = false;
        applyNow();
    } while (g_applyAgain.load());
    g_applying = false;
    vTaskDelete(nullptr);
}
} // namespace

void Net_applyPrefs(bool wait)
{
    if (wait)
    {
        applyNow();
        return;
    }
    if (g_applying.exchange(true))
    {
        g_applyAgain = true;
        return;
    }
    if (xTaskCreate(applyTask, "netapply", 6144, nullptr, 3, nullptr) != pdPASS)
    {
        g_applying = false;
        applyNow(); // no memory for a task: do it here rather than not at all
    }
}

bool Net_applying() { return g_applying.load(); }

NetState Net_state()
{
    NetState state{};
    state.active = NightMare::GetActiveConnection();
    state.preferred = NightMare::GetPreferredConnection();
    state.connection = NightMare::GetConnectionState();
    state.wifiIp = NightMare::WiFiIP_state() == NightMare::ConnectivityState::CONNECTED;
    state.mqtt = NightMare::Mqtt_state() == NightMare::ConnectivityState::CONNECTED;
    state.espNow = false;
    state.espNowEnabled = false;
#if NM_NETWORK_ESPNOW
    state.espNowEnabled = NightMare::EspNow_enabled();
    state.espNow = NightMare::EspNow_state() == NightMare::ConnectivityState::CONNECTED;
#endif
    return state;
}

NetStats Net_stats()
{
    const NightMare::DeliveryStats delivery = NightMare::GetDeliveryStats();
    return {delivery.queued + delivery.dropped, delivery.delivered, delivery.dropped + g_oversize.load(),
            g_bytes.load(), g_connects.load(), delivery.highWater};
}

void Net_setTrace(bool on) { g_trace.store(on); }
bool Net_trace() { return g_trace.load(); }
