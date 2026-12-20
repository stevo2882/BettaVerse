#pragma once
// Board-only glue between the data task (api_local.cpp) and the network side
// (net_local.cpp). Both run on core 0; the UI only sees api.h.
#include "api.h"
#include "auth.h"
#include "kidlock.h"
#include "probe.h"
#include "settings.h"
#include "store.h"
#include <stddef.h>

// The store and its lock (api_local.cpp). Hold the lock for every store call.
Store& local_store();
void   local_lock();
void   local_unlock();
Now    local_now();
ProbeStatus local_probe();   // the temperature probe now (any task)
Auth&  local_auth();         // the device password (hold the store lock)
KidLock& local_kid();        // kid mode's PIN (hold the store lock)
Settings& local_settings();  // names and the probe's pin (hold the store lock)
const char* local_build();   // this firmware's build date and time (the .ino): a label
StorageWhere local_storage_where();   // where the log is kept, set once at boot (card.h)

// Wi-Fi (home network + setup hotspot), mDNS, NTP and the web server (net_local.cpp).
void net_begin();                  // once, before the data task starts
void net_loop();                   // every data-task pass (~10 ms)
void net_fill(Snapshot* s);        // wifi_ok, ap_active, net_hint (safe from the UI core)
void net_info(DeviceInfo* d);      // the network fields (data task only)
void net_forget();                 // forget the saved network, hotspot on (data task only)
