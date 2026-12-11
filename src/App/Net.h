#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string>

#include <NightMare.h>

#include "NetTypes.h"

// The panel's link to the NightMare network.
//
// NightMareNetwork owns the transports (ESP-NOW preferred when it is on, MQTT the fallback) and the failover between them.
// This file owns three things on top:
//
//   1. THE THREADING BOUNDARY. All application state -- the registry, the
//      notification model, the explorer -- belongs to the LVGL task. The library
//      queues its callbacks (NM_MESSAGE_QUEUE_DEPTH, NM_DELIVER_IN_TICK 0) and
//      Net_drain() (an lv_timer, see App_begin) runs them through
//      NightMare::DeliverEvents() on the LVGL task. Nothing in the app is ever
//      touched from a library task.
//
//   2. THE SUBSCRIPTION COUNT. The library keeps the filters and reinstalls them on
//      every (re)connect, whichever transport that is; this counts their users so
//      a filter is dropped only when the last one lets go.
//
//   3. A SNAPSHOT of transport health for the status bar and notifications.
//
// Publishing is safe from any task.

/// A transport layer changed state. Mirrors NightMare::NetworkStatusEvent.
struct NetStatus
{
    NightMare::NetworkLayer layer;
    NightMare::ConnectivityState state;
    NightMare::ConnectivityState previous;
    bool up;
};

using NetMessageFn = void (*)(const NetMessage &message);
using NetStatusFn = void (*)(const NetStatus &status);
using NetConnectedFn = void (*)();

/// Install the library callbacks and the standing subscriptions. Call once, after
/// App_begin() set up the inbox and before startNightMareESP().
void Net_begin();

/// Listeners, all called on the LVGL task from Net_drain(). Up to 8 of each.
bool Net_onMessage(NetMessageFn fn);
bool Net_onStatus(NetStatusFn fn);
/// Called (on the LVGL task) each time a transport (re)connects, after the
/// standing subscriptions were replayed.
bool Net_onConnected(NetConnectedFn fn);

/// Deliver queued messages and status changes to the listeners, spending at most
/// `budgetMs`. Call from an lv_timer.
void Net_drain(uint32_t budgetMs);

/// Subscribe now (if a transport is up) and on every reconnect. Reference-counted:
/// each Net_subscribe needs a matching Net_unsubscribe before the filter is dropped.
/// `global` takes the filter as an absolute MQTT topic, outside the NightMare namespace prefix (for topics that are not
/// NightMare's, such as the Stackport bridge); pass the same value to the matching Net_unsubscribe.
void Net_subscribe(const std::string &filter, bool global = false);
void Net_unsubscribe(const std::string &filter, bool global = false);

bool Net_publish(const std::string &topic, const std::string &payload, bool retained = false);
bool Net_publishBytes(const std::string &topic, const uint8_t *payload, size_t length,
                      bool retained = false);

/// Make the running services match Prefs: the Wi-Fi station on or off, and exactly one of MQTT / ESP-NOW / neither. Call once
/// after startNightMareESP() (the build sets NM_WIFI_AUTO=0 and NM_ESPNOW_AUTO=0, so nothing has started by itself) and again
/// whenever a setting changes. LVGL task; may block for a moment while a service stops.
/// Bring the Wi-Fi station and the chosen transport in line with Prefs. From the UI call it as is: it runs on its own task
/// (see Net_applying()). `wait` runs it here, to completion: for start-up, before the NightMare task exists.
void Net_applyPrefs(bool wait = false);
/// True while a change is being applied.
bool Net_applying();

// Which link carries what, with both ESP-NOW and MQTT on:
//   ESP-NOW (the transport)  everything the library does for this panel as an NMNW node: its own resources, the resources it
//                            binds (AC, light, bed light, vacuum), its console, time sync and presence.
//   MQTT                     Stackport (global topics) and every filter given to Net_subscribe() without global: the
//                            Explorer's network-wide view (+/status, +/resource/+/state, manifests, telemetry), MQTTP
//                            replies and the forecast. Those follow the transport instead while MQTT is off.
// If the gateway session drops, MQTT becomes the transport and carries everything, as the library does on its own.

/// True while the app's namespaced filters are on MQTT rather than the transport (see above).
bool Net_observeOnMqtt();

/// Snapshot of transport health.
struct NetState
{
    NightMare::ConnectionType active;    // which transport carries traffic (AUTO: none)
    NightMare::ConnectionType preferred; // which one the user asked for
    NightMare::ConnectionState connection;
    bool wifiIp;   // station has an address
    bool mqtt;     // MQTT connected
    bool espNow;   // ESP-NOW session up
    bool espNowEnabled; // the ESP-NOW service is on (it may not have a session yet)
};
NetState Net_state();

/// Counters. `dropped` should stay 0; a rising count means the LVGL task is not
/// draining fast enough (or a message exceeded NET_MAX_PAYLOAD).
struct NetStats
{
    uint32_t received;
    uint32_t delivered;
    uint32_t dropped;
    uint32_t bytes;
    uint32_t connects;
    uint32_t inboxHighWater;
};
NetStats Net_stats();

/// Log every received topic to the serial console. For debugging on hardware.
void Net_setTrace(bool on);
bool Net_trace();

/// Largest message the inbox accepts (a 16KB manifest plus slack).
#define NET_MAX_PAYLOAD (20 * 1024)
