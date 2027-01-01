#pragma once

// A synchronous registry for the POSIX route test. Only this test target
// includes this directory. No server, system graph or audio device is used.
#include <cstdint>
#include <cstdio>
#include <unistd.h>

using std::uint32_t;
constexpr uint32_t PW_VERSION_NODE_EVENTS = 0, PW_VERSION_DEVICE_EVENTS = 0,
    PW_VERSION_CLIENT_EVENTS = 0, PW_VERSION_LINK_EVENTS = 0,
    PW_VERSION_REGISTRY_EVENTS = 0, PW_VERSION_CORE_EVENTS = 0,
    PW_VERSION_REGISTRY = 0, PW_VERSION_NODE = 0, PW_VERSION_DEVICE = 0,
    PW_VERSION_CLIENT = 0, PW_VERSION_LINK = 0, PW_ID_CORE = 0, SPA_ID_INVALID = ~0u;
constexpr auto PW_TYPE_INTERFACE_Node = "node", PW_TYPE_INTERFACE_Device = "device",
    PW_TYPE_INTERFACE_Client = "client", PW_TYPE_INTERFACE_Link = "link";
struct spa_dict_item { const char *key, *value; };
struct spa_dict { int size; const spa_dict_item *items; };
#define spa_dict_for_each(i, d) for (i = (d)->items; i < (d)->items + (d)->size; ++i)
struct spa_hook {};
struct pw_node_info { const spa_dict *props; };
using pw_device_info = pw_node_info;
using pw_client_info = pw_node_info;
struct pw_link_info { uint32_t input_node_id, output_node_id; };
struct pw_node_events { uint32_t version; void (*info)(void *, const pw_node_info *); };
using pw_device_events = pw_node_events;
using pw_client_events = pw_node_events;
struct pw_link_events { uint32_t version; void (*info)(void *, const pw_link_info *); };
struct pw_registry_events {
  uint32_t version;
  void (*global)(void *, uint32_t, uint32_t, const char *, uint32_t, const spa_dict *);
  void (*global_remove)(void *, uint32_t);
};
struct pw_core_events {
  uint32_t version;
  void (*done)(void *, uint32_t, int);
  void (*error)(void *, uint32_t, int, int, const char *);
};
struct pw_main_loop {};
struct pw_context {};
struct pw_proxy { int id; };
struct pw_core {};
using pw_registry = pw_proxy;
using pw_client = pw_proxy;
using pw_device = pw_proxy;
using pw_link = pw_proxy;
using pw_node = pw_proxy;

namespace fake_pipewire {
inline int connects = 0, bindings = 0, syncs = 0, disposed = 0;
inline bool restart = false, initial = true, removeSink = false, change = false, bluetooth = false;
inline const pw_core_events *core;
inline const pw_registry_events *registry;
inline const pw_node_events *sink;
inline void *coreData, *registryData, *sinkData;
}

inline void pw_init(void *, void *) {}
inline auto pw_main_loop_new(void *) { return new pw_main_loop{}; }
inline auto pw_main_loop_get_loop(pw_main_loop *loop) { return loop; }
inline auto pw_context_new(pw_main_loop *, void *, int) { return new pw_context{}; }
inline auto pw_context_connect(pw_context *, void *, int) {
  ++fake_pipewire::connects;
  fake_pipewire::initial = true;
  return new pw_core{};
}
inline void pw_core_add_listener(pw_core *, spa_hook *, const pw_core_events *events, void *data) {
  fake_pipewire::core = events;
  fake_pipewire::coreData = data;
}
inline auto pw_core_get_registry(pw_core *, uint32_t, int) { return new pw_registry{}; }
inline void pw_registry_add_listener(pw_registry *, spa_hook *, const pw_registry_events *events, void *data) {
  fake_pipewire::registry = events;
  fake_pipewire::registryData = data;
}
inline auto pw_registry_bind(pw_registry *, int id, const char *, uint32_t, int) {
  ++fake_pipewire::bindings;
  return new pw_proxy{id};
}
inline void pw_proxy_destroy(pw_proxy *proxy) { ++fake_pipewire::disposed; delete proxy; }
inline void pw_core_disconnect(pw_core *p) { delete p; }
inline void pw_context_destroy(pw_context *p) { delete p; }
inline void pw_main_loop_destroy(pw_main_loop *p) { delete p; }
inline void pw_node_add_listener(pw_node *node, spa_hook *, const pw_node_events *events, void *data) {
  if (node->id == 2) {
    fake_pipewire::sink = events;
    fake_pipewire::sinkData = data;
  }
}
inline void pw_device_add_listener(pw_device *, spa_hook *, const pw_device_events *, void *) {}
inline void pw_client_add_listener(pw_client *, spa_hook *, const pw_client_events *, void *) {}
inline void pw_link_add_listener(pw_link *, spa_hook *, const pw_link_events *events, void *data) {
  pw_link_info link{2, 1};
  events->info(data, &link);
}
inline int pw_core_sync(pw_core *, uint32_t, int) { return ++fake_pipewire::syncs; }
inline int pw_loop_iterate(pw_main_loop *, int) {
  using namespace fake_pipewire;
  if (restart) {
    restart = false;
    core->error(coreData, 0, 0, -1, "server stopped");
    return -1;
  }
  char pid[24];
  std::snprintf(pid, sizeof(pid), "%d", static_cast<int>(getpid()));
  const spa_dict_item source[] = {{"application.process.id", pid}};
  const spa_dict_item properties[] = {{"media.class", "Audio/Sink"}, {"device.api", bluetooth ? "bluez5" : "alsa"}};
  const spa_dict owner{1, source}, output{2, properties};
  if (initial) {
    initial = false;
    registry->global(registryData, 1, 0, PW_TYPE_INTERFACE_Node, 0, &owner);
    registry->global(registryData, 2, 0, PW_TYPE_INTERFACE_Node, 0, &output);
    registry->global(registryData, 3, 0, PW_TYPE_INTERFACE_Link, 0, nullptr);
  }
  if (change) {
    change = false;
    const pw_node_info info{&output};
    sink->info(sinkData, &info);
  }
  if (removeSink) {
    removeSink = false;
    registry->global_remove(registryData, 2);
  }
  core->done(coreData, 0, syncs);
  return 1;
}
