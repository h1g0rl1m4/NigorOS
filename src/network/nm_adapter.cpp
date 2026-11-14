#include "nm_adapter.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>
#include <sys/socket.h>
#include <time.h>

namespace nigor::network::detail {
std::string connectivity_name(NMConnectivityState c) {
    switch (c) {
    case NM_CONNECTIVITY_NONE: return "none";
    case NM_CONNECTIVITY_PORTAL: return "portal";
    case NM_CONNECTIVITY_LIMITED: return "limited";
    case NM_CONNECTIVITY_FULL: return "full";
    default: return "unknown";
    }
}
Error from_nm_reason(unsigned reason, const std::string& stage) {
    ErrorCode code = ErrorCode::ASSOCIATION_FAILED;
    switch (reason) {
    case NM_DEVICE_STATE_REASON_NO_SECRETS: code = ErrorCode::SECRETS_REQUIRED; break;
    // Supplicant failure alone does NOT establish an incorrect password.
    case NM_DEVICE_STATE_REASON_SUPPLICANT_FAILED:
    case NM_DEVICE_STATE_REASON_SUPPLICANT_DISCONNECT: code = ErrorCode::ASSOCIATION_FAILED; break;
    case NM_DEVICE_STATE_REASON_SUPPLICANT_CONFIG_FAILED: code = ErrorCode::PROFILE_INVALID; break;
    case NM_DEVICE_STATE_REASON_SUPPLICANT_TIMEOUT: code = ErrorCode::TIMEOUT; break;
    case NM_DEVICE_STATE_REASON_DHCP_START_FAILED:
    case NM_DEVICE_STATE_REASON_DHCP_ERROR:
    case NM_DEVICE_STATE_REASON_DHCP_FAILED: code = ErrorCode::DHCP_FAILED; break;
    case NM_DEVICE_STATE_REASON_IP_CONFIG_UNAVAILABLE:
    case NM_DEVICE_STATE_REASON_IP_CONFIG_EXPIRED: code = ErrorCode::IP_CONFIG_FAILED; break;
    case NM_DEVICE_STATE_REASON_SSID_NOT_FOUND: code = ErrorCode::NETWORK_NOT_FOUND; break;
    case NM_DEVICE_STATE_REASON_REMOVED: code = ErrorCode::NO_HARDWARE; break;
    case NM_DEVICE_STATE_REASON_NOW_UNMANAGED: code = ErrorCode::UNMANAGED_DEVICE; break;
    default: break;
    }
    return make_error(code, stage, "NMDeviceStateReason=" + std::to_string(reason));
}
Error from_gerror(const GError* e, const std::string& stage) {
    if (!e) return make_error(ErrorCode::INTERNAL, stage);
    ErrorCode code = stage == "scan" ? ErrorCode::SCAN_FAILED :
        stage == "initialization" ? ErrorCode::DAEMON_UNAVAILABLE : ErrorCode::INTERNAL;
    if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED)) code = ErrorCode::CANCELLED;
    else if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_TIMED_OUT) ||
             g_error_matches(e, G_DBUS_ERROR, G_DBUS_ERROR_TIMEOUT) ||
             g_error_matches(e, G_DBUS_ERROR, G_DBUS_ERROR_NO_REPLY)) code = ErrorCode::TIMEOUT;
    else if (g_error_matches(e, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN) ||
             g_error_matches(e, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER) ||
             g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CLOSED) ||
             g_error_matches(e, NM_CLIENT_ERROR, NM_CLIENT_ERROR_MANAGER_NOT_RUNNING)) code = ErrorCode::DAEMON_UNAVAILABLE;
    else if (g_error_matches(e, G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED) ||
             g_error_matches(e, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED) ||
             g_error_matches(e, NM_SETTINGS_ERROR, NM_SETTINGS_ERROR_PERMISSION_DENIED) ||
             g_error_matches(e, NM_SECRET_AGENT_ERROR, NM_SECRET_AGENT_ERROR_PERMISSION_DENIED) ||
             g_error_matches(e, NM_MANAGER_ERROR, NM_MANAGER_ERROR_PERMISSION_DENIED) ||
             g_error_matches(e, NM_AGENT_MANAGER_ERROR, NM_AGENT_MANAGER_ERROR_PERMISSION_DENIED))
        code = ErrorCode::PERMISSION_DENIED;
    else if (g_error_matches(e, NM_AGENT_MANAGER_ERROR, NM_AGENT_MANAGER_ERROR_NO_SECRETS) ||
             g_error_matches(e, NM_SECRET_AGENT_ERROR, NM_SECRET_AGENT_ERROR_NO_SECRETS)) code = ErrorCode::SECRETS_REQUIRED;
    else if (g_error_matches(e, NM_AGENT_MANAGER_ERROR, NM_AGENT_MANAGER_ERROR_USER_CANCELED) ||
             g_error_matches(e, NM_SECRET_AGENT_ERROR, NM_SECRET_AGENT_ERROR_USER_CANCELED)) code = ErrorCode::CANCELLED;
    else if (g_error_matches(e, NM_SETTINGS_ERROR, NM_SETTINGS_ERROR_UUID_EXISTS) ||
             g_error_matches(e, NM_SETTINGS_ERROR, NM_SETTINGS_ERROR_INVALID_CONNECTION) ||
             g_error_matches(e, NM_SETTINGS_ERROR, NM_SETTINGS_ERROR_INVALID_ARGUMENTS) ||
             g_error_matches(e, NM_SETTINGS_ERROR, NM_SETTINGS_ERROR_READ_ONLY_CONNECTION) ||
             e->domain == NM_CONNECTION_ERROR ||
             g_error_matches(e, NM_DEVICE_ERROR, NM_DEVICE_ERROR_INVALID_ARGUMENT) ||
             g_error_matches(e, NM_DEVICE_ERROR, NM_DEVICE_ERROR_INVALID_CONNECTION) ||
             g_error_matches(e, NM_DEVICE_ERROR, NM_DEVICE_ERROR_INCOMPATIBLE_CONNECTION)) code = ErrorCode::PROFILE_INVALID;
    else if (g_error_matches(e, NM_MANAGER_ERROR, NM_MANAGER_ERROR_UNKNOWN_DEVICE) ||
             g_error_matches(e, NM_MANAGER_ERROR, NM_MANAGER_ERROR_UNKNOWN_CONNECTION) ||
             g_error_matches(e, NM_DEVICE_ERROR, NM_DEVICE_ERROR_SPECIFIC_OBJECT_NOT_FOUND)) code = ErrorCode::NETWORK_NOT_FOUND;
    else if (e->domain == G_RESOLVER_ERROR) code = ErrorCode::DNS_FAILED;
    // Deliberately exclude e->message: third-party errors may echo secrets.
    const char* domain = g_quark_to_string(e->domain);
    return make_error(code, stage, "domain=" + std::string(domain ? domain : "unknown") +
                      ";code=" + std::to_string(e->code));
}
namespace {
bool valid_bssid(const std::string& s) {
    if (s.empty()) return true;
    if (s.size() != 17) return false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (i % 3 == 2) { if (s[i] != ':') return false; }
        else if (!std::isxdigit(static_cast<unsigned char>(s[i]))) return false;
    }
    return true;
}
std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}
std::string str(const char* p) { return p ? p : ""; }
std::string path(NMObject* p) { return p ? str(nm_object_get_path(p)) : ""; }
std::string permission(NMClient* c, NMClientPermission p) {
    switch (nm_client_get_permission_result(c, p)) {
    case NM_CLIENT_PERMISSION_RESULT_YES: return "yes";
    case NM_CLIENT_PERMISSION_RESULT_NO: return "no";
    case NM_CLIENT_PERMISSION_RESULT_AUTH: return "auth";
    default: return "unknown";
    }
}
std::string state_name(NMDeviceState state) {
    switch (state) {
    case NM_DEVICE_STATE_UNMANAGED: return "unmanaged";
    case NM_DEVICE_STATE_UNAVAILABLE: return "unavailable";
    case NM_DEVICE_STATE_DISCONNECTED: return "disconnected";
    case NM_DEVICE_STATE_PREPARE: return "prepare";
    case NM_DEVICE_STATE_CONFIG: return "config";
    case NM_DEVICE_STATE_NEED_AUTH: return "need-auth";
    case NM_DEVICE_STATE_IP_CONFIG: return "ip-config";
    case NM_DEVICE_STATE_IP_CHECK: return "ip-check";
    case NM_DEVICE_STATE_SECONDARIES: return "secondaries";
    case NM_DEVICE_STATE_ACTIVATED: return "activated";
    case NM_DEVICE_STATE_DEACTIVATING: return "deactivating";
    case NM_DEVICE_STATE_FAILED: return "failed";
    default: return "unknown";
    }
}
std::string kind(NMDevice* d) {
    if (NM_IS_DEVICE_WIFI(d)) return "wifi";
    if (NM_IS_DEVICE_ETHERNET(d)) return "ethernet";
    if (nm_device_get_device_type(d) == NM_DEVICE_TYPE_LOOPBACK) return "loopback";
    return "other";
}
std::string security(NMAccessPoint* ap) {
    const auto wpa = nm_access_point_get_wpa_flags(ap);
    const auto rsn = nm_access_point_get_rsn_flags(ap);
    if ((wpa | rsn) & (NM_802_11_AP_SEC_KEY_MGMT_802_1X | NM_802_11_AP_SEC_KEY_MGMT_EAP_SUITE_B_192))
        return "enterprise";
    if (rsn & NM_802_11_AP_SEC_KEY_MGMT_SAE) return "wpa3";
    if (rsn & NM_802_11_AP_SEC_KEY_MGMT_PSK) return "wpa2";
    if (wpa & NM_802_11_AP_SEC_KEY_MGMT_PSK) return "wpa";
    if ((wpa | rsn) != 0) return "unknown"; // OWE needs its own key management, not open.
    return (nm_access_point_get_flags(ap) & NM_802_11_AP_FLAGS_PRIVACY) ? "wep" : "open";
}
std::string band_name(unsigned mhz) {
    if (mhz >= 2400 && mhz <= 2500) return "2.4";
    if (mhz >= 4900 && mhz <= 5900) return "5";
    if (mhz >= 5925 && mhz <= 7125) return "6";
    return std::string();
}
// Password-manager profiles only: no enterprise/profile with 802.1X here.
std::string profile_security(NMConnection* c) {
    auto* sec = nm_connection_get_setting_wireless_security(c);
    if (!sec) return "open";
    const char* km = nm_setting_wireless_security_get_key_mgmt(sec);
    const std::string key = km ? km : "";
    if (key == "sae") return "wpa3";
    if (key == "wpa-psk") return "wpa2";
    if (key == "wpa-eap" || key == "ieee8021x") return "enterprise";
    if (key.empty()) return "open";
    return "unknown";
}
bool same_ssid(const std::vector<std::uint8_t>& a, GBytes* b) {
    if (!b) return a.empty();
    gsize size = 0;
    const auto* data = static_cast<const std::uint8_t*>(g_bytes_get_data(b, &size));
    return size == a.size() && std::equal(a.begin(), a.end(), data);
}
NMRemoteConnection* saved_profile(NMClient* client, const std::vector<std::uint8_t>& ssid,
                                 const std::string& security) {
    const GPtrArray* all = nm_client_get_connections(client);
    for (guint i = 0; all && i < all->len; ++i) {
        auto* conn = NM_CONNECTION(all->pdata[i]);
        if (nm_connection_get_connection_type(conn) != std::string(NM_SETTING_WIRELESS_SETTING_NAME)) continue;
        auto* wifi = nm_connection_get_setting_wireless(conn);
        if (!wifi || !same_ssid(ssid, nm_setting_wireless_get_ssid(wifi))) continue;
        if (profile_security(conn) != security || profile_scope(conn) == "foreign") continue;
        if (NM_IS_REMOTE_CONNECTION(conn)) return NM_REMOTE_CONNECTION(conn);
    }
    return nullptr;
}
struct Rfkill { bool present = false, soft = false, hard = false; };
Rfkill read_rfkill() {
    Rfkill state;
    GDir* dir = g_dir_open("/sys/class/rfkill", 0, nullptr);
    if (!dir) return state;
    const char* name;
    while ((name = g_dir_read_name(dir))) {
        gchar* type_path = g_build_filename("/sys/class/rfkill", name, "type", nullptr);
        gchar* type = nullptr;
        if (g_file_get_contents(type_path, &type, nullptr, nullptr)) {
            const std::string kind = type ? type : "";
            if (kind.find("wlan") != std::string::npos || kind.find("wifi") != std::string::npos) {
                state.present = true;
                for (const char* flag : {"soft", "hard"}) {
                    gchar* value_path = g_build_filename("/sys/class/rfkill", name, flag, nullptr);
                    gchar* value = nullptr;
                    if (g_file_get_contents(value_path, &value, nullptr, nullptr)) {
                        if (value && value[0] == '1') (std::string(flag) == "soft" ? state.soft : state.hard) = true;
                    }
                    g_free(value); g_free(value_path);
                }
            }
            g_free(type);
        }
        g_free(type_path);
    }
    g_dir_close(dir);
    return state;
}
void ip_data(NMIPConfig* ip, std::vector<std::string>& addresses) {
    if (!ip) return;
    GPtrArray* a = nm_ip_config_get_addresses(ip);
    for (guint i = 0; a && i < a->len; ++i) {
        auto* addr = static_cast<NMIPAddress*>(a->pdata[i]);
        addresses.push_back(str(nm_ip_address_get_address(addr)) + "/" + std::to_string(nm_ip_address_get_prefix(addr)));
    }
}
std::atomic<bool> real_client_live{false};
}
std::optional<Error> validate_target(const Snapshot& s, ConnectTarget& t, std::string& sec) {
    const auto fail = [](ErrorCode c) { return std::optional<Error>(make_error(c, "requested")); };
    if (t.device_id.empty() || t.ssid_bytes.size() > 32 || !valid_bssid(t.bssid)) return fail(ErrorCode::PROFILE_INVALID);
    const Network* found = nullptr;
    for (const auto& n : s.wifi.networks) {
        if (n.device_id != t.device_id || (!t.ap_path.empty() && n.ap_path != t.ap_path) ||
            (!t.bssid.empty() && lower(n.bssid) != lower(t.bssid)) ||
            (!t.ssid_bytes.empty() && !n.ssid_bytes.empty() && t.ssid_bytes != n.ssid_bytes)) continue;
        if (t.ap_path.empty() && t.bssid.empty() && t.ssid_bytes.empty()) return fail(ErrorCode::PROFILE_INVALID);
        if (!found || n.signal.value_or(0) > found->signal.value_or(0)) found = &n;
    }
    if (!found) return fail(ErrorCode::NETWORK_NOT_FOUND);
    if (t.ssid_bytes.empty()) t.ssid_bytes = found->ssid_bytes;
    if (t.ssid_bytes.empty() || t.ssid_bytes.size() > 32) return fail(ErrorCode::PROFILE_INVALID);
    sec = found->security;
    if (sec != "open" && sec != "wpa" && sec != "wpa2" && sec != "wpa3")
        return fail(ErrorCode::PROFILE_INVALID); // fail closed: no insecure downgrade.
    t.ap_path = found->ap_path; t.bssid = found->bssid;
    return {};
}
bool valid_personal_secret(const SecretBuffer& b, const std::string& sec) {
    const auto& a = b.bytes();
    if (std::find(a.begin(), a.end(), 0) != a.end()) return false;
    if (sec == "wpa3") return !a.empty() && a.size() <= 63 &&
        g_utf8_validate(reinterpret_cast<const char*>(a.data()), static_cast<gssize>(a.size()), nullptr);
    if (sec != "wpa" && sec != "wpa2") return false;
    if (a.size() == 64) return std::all_of(a.begin(), a.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
    return a.size() >= 8 && a.size() <= 63 &&
        g_utf8_validate(reinterpret_cast<const char*>(a.data()), static_cast<gssize>(a.size()), nullptr);
}

NMConnection* build_personal_profile(const Command& c, const SecretBuffer& secret,
                                     NMConnection* existing, GError** error) {
    const bool save = c.can_save_profile;
        NMConnection* connection = existing ? nm_simple_connection_new_clone(existing) : nm_simple_connection_new();
        nm_connection_clear_secrets(connection);
        auto* general = nm_connection_get_setting_connection(connection);
        if (!general) {
            general = NM_SETTING_CONNECTION(nm_setting_connection_new());
            nm_connection_add_setting(connection, NM_SETTING(general));
        }
        gchar* uuid = existing ? g_strdup(nm_connection_get_uuid(existing))
                               : nm_utils_uuid_generate();
        const char* existing_id = existing ? nm_connection_get_id(existing) : nullptr;
        g_object_set(general, NM_SETTING_CONNECTION_ID,
            existing_id && *existing_id ? existing_id : "Nigor Network Flow",
            NM_SETTING_CONNECTION_UUID, uuid,
            NM_SETTING_CONNECTION_TYPE, NM_SETTING_WIRELESS_SETTING_NAME,
            NM_SETTING_CONNECTION_AUTOCONNECT, save ? TRUE : FALSE, nullptr); g_free(uuid);
        // Memory-only profiles are restricted to the current user; system ones are shared.
        if (!existing && !save) nm_setting_connection_add_permission(general, "user", g_get_user_name(), nullptr);
        auto* wifi = nm_connection_get_setting_wireless(connection);
        if (!wifi) {
            wifi = NM_SETTING_WIRELESS(nm_setting_wireless_new());
            nm_connection_add_setting(connection, NM_SETTING(wifi));
        }
        GBytes* ssid = g_bytes_new(c.target.ssid_bytes.data(), c.target.ssid_bytes.size());
        g_object_set(wifi, NM_SETTING_WIRELESS_SSID, ssid, NM_SETTING_WIRELESS_MODE, "infrastructure", nullptr);
        // Pinning a BSSID disables roaming between APs of the same SSID: only on request.
        g_object_set(wifi, NM_SETTING_WIRELESS_BSSID,
            c.target.pin_bssid && !c.target.bssid.empty() ? c.target.bssid.c_str() : nullptr, nullptr);
        g_bytes_unref(ssid);
        if (c.security != "open") {
            auto* sec = nm_connection_get_setting_wireless_security(connection);
            if (!sec) {
                sec = NM_SETTING_WIRELESS_SECURITY(nm_setting_wireless_security_new());
                nm_connection_add_setting(connection, NM_SETTING(sec));
            }
            SecretBuffer terminated = secret.terminated();
            g_object_set(sec, NM_SETTING_WIRELESS_SECURITY_KEY_MGMT, c.security == "wpa3" ? "sae" : "wpa-psk",
                NM_SETTING_WIRELESS_SECURITY_PSK, reinterpret_cast<const char*>(terminated.bytes().data()),
                NM_SETTING_WIRELESS_SECURITY_PSK_FLAGS,
                save ? NM_SETTING_SECRET_FLAG_NONE : NM_SETTING_SECRET_FLAG_NOT_SAVED, nullptr);
            if (c.security == "wpa2" || c.security == "wpa3") nm_setting_wireless_security_add_proto(sec, "rsn");
            if (c.security == "wpa3") g_object_set(sec, NM_SETTING_WIRELESS_SECURITY_PMF,
                NM_SETTING_WIRELESS_SECURITY_PMF_REQUIRED, nullptr);
        }
        if (!nm_connection_get_setting_ip4_config(connection)) {
            auto* ip4 = nm_setting_ip4_config_new();
            g_object_set(ip4, NM_SETTING_IP_CONFIG_METHOD, "auto", nullptr); nm_connection_add_setting(connection, ip4);
        }
        if (!nm_connection_get_setting_ip6_config(connection)) {
            auto* ip6 = nm_setting_ip6_config_new();
            g_object_set(ip6, NM_SETTING_IP_CONFIG_METHOD, "auto", nullptr); nm_connection_add_setting(connection, ip6);
        }
        if (!nm_connection_verify(connection, error)) {
            nm_connection_clear_secrets(connection); g_object_unref(connection);
            return nullptr;
        }
        return connection;
}
ProfileAction profile_action(bool existing, bool supplied) {
    return !existing ? ProfileAction::Add : supplied ? ProfileAction::Update : ProfileAction::Activate;
}
bool scan_due(bool allowed, bool stopped, bool pending, Millis now, Millis sent, Millis observed) {
    return allowed && !stopped && !pending && (sent < 0 || now - sent >= 10000) &&
           (observed < 0 || now - observed >= 10000);
}
std::string profile_scope(NMConnection* connection) {
    auto* setting = nm_connection_get_setting_connection(connection);
    if (!setting) return "foreign";
    const auto count = nm_setting_connection_get_num_permissions(setting);
    if (!count) return "system";
    bool current = false;
    for (guint32 i = 0; i < count; ++i) {
        const char *type = nullptr, *item = nullptr, *detail = nullptr;
        if (nm_setting_connection_get_permission(setting, i, &type, &item, &detail) &&
            str(type) == "user" && str(item) == g_get_user_name()) current = true;
    }
    return !current ? "foreign" : count == 1 ? "own" : "system";
}

namespace {
struct State : std::enable_shared_from_this<State> {
    GMainContext* context = nullptr;
    NMClient* client = nullptr;
    GCancellable* init_cancel = nullptr;
    GSource* fallback = nullptr;
    GSource* idle = nullptr;
    Adapter::Observe observe;
    Adapter::Complete complete;
    bool stopped = false, shutdown_waiting = false, silent_scan = false;
    std::uint64_t scan_sequence = 0;
    std::map<std::string, Millis> scan_sent;
    unsigned in_flight = 0;
    std::function<void()> stop_done;
    struct Watch { GObject* object; gulong handler; };
    std::vector<Watch> watches;
    struct Cancellation { Token token; GCancellable* value; std::string device_id; };
    std::map<std::string, Cancellation> cancellations;
    struct ScanWait { Command command; gint64 before = -1; bool acknowledged = false; };
    std::map<std::string, ScanWait> scan_waits;
    ~State() {
        for (const auto& c : cancellations) g_object_unref(c.second.value);
        g_clear_object(&init_cancel); g_clear_object(&client);
    }
    void unwatch() {
        for (const auto& w : watches) {
            g_signal_handler_disconnect(w.object, w.handler); g_object_unref(w.object);
        }
        watches.clear();
    }
    void watch(GObject* o, std::set<GObject*>& seen) {
        if (!o || !seen.insert(o).second) return;
        const gulong id = g_signal_connect(o, "notify", G_CALLBACK(+[](GObject*, GParamSpec*, gpointer p) {
            static_cast<State*>(p)->schedule();
        }), this);
        watches.push_back({G_OBJECT(g_object_ref(o)), id});
    }
    void schedule() {
        if (stopped || idle) return;
        idle = g_idle_source_new();
        auto* self = new std::shared_ptr<State>(shared_from_this());
        g_source_set_callback(idle, [](gpointer p) -> gboolean {
            const auto s = *static_cast<std::shared_ptr<State>*>(p);
            g_source_unref(s->idle); s->idle = nullptr;
            if (!s->stopped) s->emit();
            return G_SOURCE_REMOVE;
        }, self, [](gpointer p) { delete static_cast<std::shared_ptr<State>*>(p); });
        g_source_attach(idle, context);
    }
    void emit() {
        if (stopped) return;
        Snapshot s; const auto now = monotonic_ms();
        s.observed_ms = now; s.backend.observed_ms = now;
        s.backend.daemon_running = client && nm_client_get_nm_running(client);
        s.backend.bus_owner = client ? str(nm_client_get_dbus_name_owner(client)) : "";
        s.backend.ready = s.backend.daemon_running && !s.backend.bus_owner.empty() && !nm_client_get_startup(client);
        s.backend.version = client ? str(nm_client_get_version(client)) : "";
        s.stale = !s.backend.ready;
        if (!s.backend.ready) s.backend.last_error = make_error(ErrorCode::DAEMON_UNAVAILABLE);
        unwatch(); std::set<GObject*> seen;
        if (client) {
            watch(G_OBJECT(client), seen);
            const auto id = g_signal_connect(client, "permission-changed", G_CALLBACK(+[](NMClient*, guint, guint, gpointer data) {
                static_cast<State*>(data)->schedule();
            }), this);
            watches.push_back({G_OBJECT(g_object_ref(client)), id});
            // Saved profiles change outside our window too (nmcli, another app).
            for (const char* signal_name : {"connection-added", "connection-removed"}) {
                const gulong handler = g_signal_connect(client, signal_name,
                    G_CALLBACK(+[](NMClient*, NMRemoteConnection*, gpointer data) {
                        static_cast<State*>(data)->schedule();
                    }), this);
                watches.push_back({G_OBJECT(g_object_ref(client)), handler});
            }
        }
        if (!s.backend.ready) { observe(std::move(s)); return; }
        s.permissions.can_scan = permission(client, NM_CLIENT_PERMISSION_WIFI_SCAN);
        s.permissions.can_toggle_wifi = permission(client, NM_CLIENT_PERMISSION_ENABLE_DISABLE_WIFI);
        s.permissions.can_activate = permission(client, NM_CLIENT_PERMISSION_NETWORK_CONTROL);
        s.permissions.can_modify_profile = permission(client, NM_CLIENT_PERMISSION_SETTINGS_MODIFY_OWN);
        s.permissions.can_modify_system = permission(client, NM_CLIENT_PERMISSION_SETTINGS_MODIFY_SYSTEM);
        s.permissions.observed_ms = now;
        s.radio.software_enabled = nm_client_wireless_get_enabled(client);
        s.radio.observed_ms = now;
        s.wifi.observed_ms = now; s.wifi.scan.observed_ms = now;
        // Saved profiles first: an AP row can then state truthfully whether it is known.
        const GPtrArray* profiles = nm_client_get_connections(client);
        for (guint i = 0; profiles && i < profiles->len; ++i) {
            auto* conn = NM_CONNECTION(profiles->pdata[i]);
            if (nm_connection_get_connection_type(conn) != std::string(NM_SETTING_WIRELESS_SETTING_NAME)) continue;
            auto* wset = nm_connection_get_setting_wireless(conn);
            if (!wset) continue;
            watch(G_OBJECT(conn), seen);
            const auto changed = g_signal_connect(conn, "changed",
                G_CALLBACK(+[](NMConnection*, gpointer data) { static_cast<State*>(data)->schedule(); }), this);
            watches.push_back({G_OBJECT(g_object_ref(conn)), changed});
            KnownNetwork known;
            known.scope = profile_scope(conn);
            known.profile_saved = NM_IS_REMOTE_CONNECTION(conn) &&
                                  !nm_remote_connection_get_unsaved(NM_REMOTE_CONNECTION(conn));
            known.profile_path = path(NM_OBJECT(conn));
            known.uuid = str(nm_connection_get_uuid(conn));
            known.security = profile_security(conn);
            if (GBytes* ssid = nm_setting_wireless_get_ssid(wset)) {
                gsize size = 0;
                const auto* data = static_cast<const std::uint8_t*>(g_bytes_get_data(ssid, &size));
                if (size) known.ssid_bytes.assign(data, data + size);
                if (size) { char* text = nm_utils_ssid_to_utf8(data, size); known.ssid_display = str(text); g_free(text); }
            }
            if (known.ssid_display.empty()) known.ssid_display = "Rede oculta";
            auto* general = nm_connection_get_setting_connection(conn);
            known.autoconnect = general && nm_setting_connection_get_autoconnect(general);
            // NM stores this timestamp in seconds; keep the unit explicit in the field name.
            if (general) known.last_used_ms = static_cast<Millis>(nm_setting_connection_get_timestamp(general)) * 1000;
            s.wifi.known.push_back(std::move(known));
        }
        const GPtrArray* devices = nm_client_get_devices(client);
        for (guint i = 0; devices && i < devices->len; ++i) {
            auto* dev = NM_DEVICE(devices->pdata[i]);
            watch(G_OBJECT(dev), seen);
            Device d; d.id = path(NM_OBJECT(dev)); d.ifname = str(nm_device_get_iface(dev));
            d.kind = kind(dev); d.managed = nm_device_get_managed(dev);
            d.state = state_name(nm_device_get_state(dev)); d.state_reason = nm_device_get_state_reason(dev);
            d.carrier = (nm_device_get_interface_flags(dev) & NM_DEVICE_INTERFACE_FLAG_LOWER_UP) != 0;
            d.observed_ms = now;
            auto* active = nm_device_get_active_connection(dev);
            if (active) {
                watch(G_OBJECT(active), seen);
                d.active_connection_id = str(nm_active_connection_get_id(active));
                d.active_connection_path = path(NM_OBJECT(active));
                d.default4 = nm_active_connection_get_default(active);
            }
            auto* ip4 = nm_device_get_ip4_config(dev);
            auto* ip6 = nm_device_get_ip6_config(dev);
            if (ip4) {
                watch(G_OBJECT(ip4), seen); d.gateway4 = str(nm_ip_config_get_gateway(ip4));
                GPtrArray* routes = nm_ip_config_get_routes(ip4);
                for (guint j = 0; routes && j < routes->len; ++j) {
                    auto* r = static_cast<NMIPRoute*>(routes->pdata[j]);
                    if (nm_ip_route_get_prefix(r) == 0 && nm_ip_route_get_metric(r) >= 0) {
                        const auto m = nm_ip_route_get_metric(r);
                        if (!d.metric || m < *d.metric) d.metric = m;
                    }
                }
            }
            if (ip6) watch(G_OBJECT(ip6), seen);
            ip_data(ip4, d.ip4); ip_data(ip6, d.ip6);
            s.devices.push_back(std::move(d));
            if (!NM_IS_DEVICE_WIFI(dev)) continue;
            ++s.radio.wifi_device_count;
            auto* wifi = NM_DEVICE_WIFI(dev);
            const auto scan = nm_device_wifi_get_last_scan(wifi);
            if (scan >= 0) {
                timespec boot{}; clock_gettime(CLOCK_BOOTTIME, &boot);
                const auto boot_ms = static_cast<Millis>(boot.tv_sec) * 1000 + boot.tv_nsec / 1000000;
                const auto observed_scan = now - std::max<Millis>(0, boot_ms - scan);
                if (!s.wifi.scan.last_scan_ms || observed_scan > *s.wifi.scan.last_scan_ms)
                    s.wifi.scan.last_scan_ms = observed_scan;
            }
            const auto* aps = nm_device_wifi_get_access_points(wifi);
            for (guint j = 0; aps && j < aps->len; ++j) {
                auto* ap = NM_ACCESS_POINT(aps->pdata[j]); watch(G_OBJECT(ap), seen);
                Network n; n.device_id = path(NM_OBJECT(dev)); n.ap_path = path(NM_OBJECT(ap));
                n.bssid = str(nm_access_point_get_bssid(ap)); n.observed_ms = now;
                n.signal = std::min<unsigned>(100, nm_access_point_get_strength(ap)); n.security = security(ap);
                n.active = nm_device_wifi_get_active_access_point(wifi) == ap;
                n.frequency_mhz = nm_access_point_get_frequency(ap);
                n.band = band_name(n.frequency_mhz);
                GBytes* ssid = nm_access_point_get_ssid(ap);
                if (ssid) {
                    gsize size = 0; const auto* data = static_cast<const std::uint8_t*>(g_bytes_get_data(ssid, &size));
                    if (size) n.ssid_bytes.assign(data, data + size);
                    if (size) { char* text = nm_utils_ssid_to_utf8(data, size); n.display_name = str(text); g_free(text); }
                }
                if (n.display_name.empty()) n.display_name = "Rede oculta";
                for (const auto& known : s.wifi.known) {
                    if (known.security == n.security && known.ssid_bytes == n.ssid_bytes) { n.known = true; break; }
                }
                s.wifi.networks.push_back(std::move(n));
            }
        }
        s.radio.wifi_present = s.radio.wifi_device_count != 0; // NEVER the global hardware-enabled flag.
        if (s.radio.wifi_present) {
            const bool hw = nm_client_wireless_hardware_get_enabled(client);
            s.radio.hardware_enabled = hw ? "true" : "false"; s.radio.blocked = hw ? "false" : "true";
            if (const auto rfkill = read_rfkill(); rfkill.present) {
                s.radio.rfkill_soft = rfkill.soft; s.radio.rfkill_hard = rfkill.hard;
            }
            s.wifi.scan.state = "idle";
        }
        auto* primary = nm_client_get_primary_connection(client);
        if (!primary) {
            const auto* active = nm_client_get_active_connections(client);
            for (guint i = 0; active && i < active->len; ++i) {
                auto* a = NM_ACTIVE_CONNECTION(active->pdata[i]);
                if (nm_active_connection_get_default(a) || nm_active_connection_get_default6(a)) { primary = a; break; }
            }
        }
        if (primary) {
            watch(G_OBJECT(primary), seen);
            s.active.connection_id = str(nm_active_connection_get_id(primary));
            s.active.uuid = str(nm_active_connection_get_uuid(primary));
            const auto t = str(nm_active_connection_get_connection_type(primary));
            s.active.type = t == "802-3-ethernet" ? "ethernet" : t == "802-11-wireless" ? "wifi" : t;
            s.active.primary = primary == nm_client_get_primary_connection(client);
            s.active.default4 = nm_active_connection_get_default(primary);
            s.active.default6 = nm_active_connection_get_default6(primary);
            const auto* a_devices = nm_active_connection_get_devices(primary);
            if (a_devices && a_devices->len) {
                auto* d = NM_DEVICE(a_devices->pdata[0]); s.active.device_id = path(NM_OBJECT(d));
                s.connectivity.ipv4 = connectivity_name(nm_device_get_connectivity(d, AF_INET));
                s.connectivity.ipv6 = connectivity_name(nm_device_get_connectivity(d, AF_INET6));
            }
        }
        s.active.observed_ms = now;
        s.connectivity.nm = connectivity_name(nm_client_get_connectivity(client));
        // Timestamp of reading NM's evidence, NOT a fabricated external HTTP probe.
        s.connectivity.checked_ms = now; s.connectivity.observed_ms = now;
        observe(std::move(s));
        std::vector<Token> completed;
        for (const auto& entry : scan_waits) {
            const auto& wait = entry.second;
            auto* dev = nm_client_get_device_by_path(client, wait.command.device_id.c_str());
            if (wait.acknowledged && dev && NM_IS_DEVICE_WIFI(dev) &&
                nm_device_wifi_get_last_scan(NM_DEVICE_WIFI(dev)) > wait.before)
                completed.push_back(wait.command.token);
        }
        for (const auto& token : completed) {
            scan_waits.erase(token.op_id);
            Result result; result.token = token; result.scan_completed = true; complete(std::move(result));
        }
    }
    void initialize() {
        if (stopped || client || init_cancel) return;
        init_cancel = g_cancellable_new(); ++in_flight;
        nm_client_new_async(init_cancel, [](GObject*, GAsyncResult* result, gpointer p) {
            std::unique_ptr<std::shared_ptr<State>> holder(static_cast<std::shared_ptr<State>*>(p));
            const auto s = *holder; GError* error = nullptr;
            s->client = nm_client_new_finish(result, &error);
            g_clear_object(&s->init_cancel);
            if (!s->stopped) {
                if (error) {
                    Snapshot snapshot; snapshot.observed_ms = monotonic_ms();
                    snapshot.backend.last_error = from_gerror(error, "initialization");
                    s->observe(std::move(snapshot));
                } else s->emit();
            }
            g_clear_error(&error); --s->in_flight; s->maybe_stopped();
        }, new std::shared_ptr<State>(shared_from_this()));
    }
    void maybe_stopped() {
        if (!stopped || in_flight || !stop_done || shutdown_waiting) return;
        unwatch();
        if (client) {
            shutdown_waiting = true;
            // NMClient's internal GTasks must drain before stopping its context.
            nm_client_wait_shutdown(client, FALSE, nullptr,
                [](GObject*, GAsyncResult* result, gpointer data) {
                    std::unique_ptr<std::shared_ptr<State>> holder(static_cast<std::shared_ptr<State>*>(data));
                    const auto self = *holder;
                    GError* error = nullptr;
                    nm_client_wait_shutdown_finish(result, &error); g_clear_error(&error);
                    self->shutdown_waiting = false;
                    auto done = std::move(self->stop_done); done();
                }, new std::shared_ptr<State>(shared_from_this()));
            g_clear_object(&client);
            return;
        }
        auto done = std::move(stop_done); done();
    }
    struct Job {
        std::shared_ptr<State> self;
        Command command;
        GCancellable* cancellable;
        NMConnection* connection = nullptr;
        bool activate_only = false, save_profile = false, updating = false;
        NMRemoteConnection* profile = nullptr;
        std::string owner;
        Job(std::shared_ptr<State> state, const Command& cmd, GCancellable* cancel)
            : self(std::move(state)), command(cmd), cancellable(cancel),
              owner(self->client ? str(nm_client_get_dbus_name_owner(self->client)) : "") {}
        ~Job() {
            if (connection) { nm_connection_clear_secrets(connection); g_object_unref(connection); }
            g_clear_object(&profile);
            g_object_unref(cancellable);
            --self->in_flight;
            self->maybe_stopped(); // resources/secret released before announcing drain
        }
    };
    Job* job(const Command& cmd) {
        auto it = cancellations.find(cmd.token.op_id);
        if (it == cancellations.end()) it = cancellations.emplace(cmd.token.op_id,
            Cancellation{cmd.token, g_cancellable_new(), cmd.device_id}).first;
        ++in_flight;
        auto* created = new Job(shared_from_this(), cmd,
                                G_CANCELLABLE(g_object_ref(it->second.value)));
        return created;
    }
    static void finished(GObject* object, GAsyncResult* result, gpointer data) {
        std::unique_ptr<Job> j(static_cast<Job*>(data)); const auto s = j->self;
        GError* error = nullptr; Result out; out.token = j->command.token;
        out.profile_saved = j->save_profile;
        if (j->command.kind == "scan" || j->command.kind == "auto_scan")
            nm_device_wifi_request_scan_finish(NM_DEVICE_WIFI(object), result, &error);
        else if (j->command.kind == "connect" && j->updating) {
            GVariant* extra = nm_remote_connection_update2_finish(NM_REMOTE_CONNECTION(object), result, &error);
            if (extra) g_variant_unref(extra);
            const bool current = !s->stopped && s->client &&
                j->owner == str(nm_client_get_dbus_name_owner(s->client)) &&
                !g_cancellable_is_cancelled(j->cancellable);
            if (!error && current) {
                auto* dev = nm_client_get_device_by_path(s->client, j->command.device_id.c_str());
                if (dev) {
                    j->updating = false; j->activate_only = true;
                    nm_connection_clear_secrets(j->connection);
                    nm_client_activate_connection_async(s->client, NM_CONNECTION(j->profile), dev,
                        j->command.target.ap_path.c_str(), j->cancellable, finished, j.get());
                    j.release(); // same job/token/cancellable stays in_flight across Update2 -> Activate
                    return;
                }
                error = g_error_new_literal(NM_MANAGER_ERROR, NM_MANAGER_ERROR_UNKNOWN_DEVICE, "device unavailable");
            } else if (!error) {
                error = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_CANCELLED, "cancelled");
            }
        }
        else if (j->command.kind == "connect" && j->activate_only) {
            auto* active = nm_client_activate_connection_finish(NM_CLIENT(object), result, &error);
            if (active) { out.active_path = path(NM_OBJECT(active)); g_object_unref(active); }
        } else if (j->command.kind == "connect") {
            GVariant* extra = nullptr;
            auto* active = nm_client_add_and_activate_connection2_finish(NM_CLIENT(object), result, &extra, &error);
            if (active) { out.active_path = path(NM_OBJECT(active)); g_object_unref(active); }
            if (extra) g_variant_unref(extra);
        } else if (j->command.kind == "forget") {
            nm_remote_connection_delete_finish(NM_REMOTE_CONNECTION(object), result, &error);
        } else if (j->command.kind == "disconnect") nm_client_deactivate_connection_finish(NM_CLIENT(object), result, &error);
        else if (j->command.kind == "set_wifi_enabled") nm_client_dbus_set_property_finish(NM_CLIENT(object), result, &error);
        else if (j->command.kind == "check") {
            nm_client_check_connectivity_finish(NM_CLIENT(object), result, &error); out.connectivity_checked = true;
            auto* dev = s->client ? nm_client_get_device_by_path(s->client, j->command.device_id.c_str()) : nullptr;
            if (dev && !error) {
                out.checked_device = path(NM_OBJECT(dev)); out.checked_ms = monotonic_ms();
                auto* ip4 = nm_device_get_ip4_config(dev);
                const auto* addresses = ip4 ? nm_ip_config_get_addresses(ip4) : nullptr;
                out.connectivity = connectivity_name(nm_device_get_connectivity(dev,
                    addresses && addresses->len ? AF_INET : AF_INET6));
            }
        }
        if (error) out.error = from_gerror(error, j->command.kind == "check" ? "connectivity" : j->command.kind);
        if (j->command.kind == "auto_scan") {
            s->silent_scan = false;
            const auto found = s->cancellations.find(j->command.token.op_id);
            if (found != s->cancellations.end() && found->second.token == j->command.token) {
                g_object_unref(found->second.value); s->cancellations.erase(found);
            }
            if (!s->stopped) s->schedule();
            g_clear_error(&error);
            return; // no user operation/error; Job destructor still drains shutdown
        }
        if (!s->stopped) {
            const bool same_owner = s->client && j->owner == str(nm_client_get_dbus_name_owner(s->client));
            if (same_owner) {
                if (j->command.kind == "scan") {
                    const auto wait = s->scan_waits.find(j->command.token.op_id);
                    if (wait != s->scan_waits.end()) wait->second.acknowledged = !out.error;
                    s->complete(std::move(out)); s->emit();
                } else { s->emit(); s->complete(std::move(out)); }
            }
            else s->schedule();
        }
        g_clear_error(&error);
    }
};
class NmAdapter final : public Adapter {
    std::shared_ptr<State> s = std::make_shared<State>();
    GSource* scan_timer = nullptr;
    // Read-only clients must not make the radio scan: passive means passive.
    bool allow_operations_ = false;
    // Keeps the list current while a consumer exists. Silent: no Operation, no
    // error surface, and NM itself rate-limits the request.
    void auto_scan() {
        auto& st = *s;
        if (!allow_operations_ || st.stopped || !st.client || st.silent_scan ||
            !nm_client_get_nm_running(st.client) || nm_client_get_startup(st.client)) return;
        if (nm_client_get_permission_result(st.client, NM_CLIENT_PERMISSION_WIFI_SCAN) !=
            NM_CLIENT_PERMISSION_RESULT_YES) return;
        if (!nm_client_wireless_get_enabled(st.client) ||
            !nm_client_wireless_hardware_get_enabled(st.client)) return;
        const GPtrArray* devices = nm_client_get_devices(st.client);
        for (guint i = 0; devices && i < devices->len; ++i) {
            auto* dev = NM_DEVICE(devices->pdata[i]);
            if (!NM_IS_DEVICE_WIFI(dev) || !nm_device_get_managed(dev)) continue;
            const std::string device = path(NM_OBJECT(dev));
            const bool pending = std::any_of(st.cancellations.begin(), st.cancellations.end(),
                [&](const auto& entry) { return entry.second.device_id == device; });
            timespec boot{}; clock_gettime(CLOCK_BOOTTIME, &boot);
            const Millis boot_now = static_cast<Millis>(boot.tv_sec) * 1000 + boot.tv_nsec / 1000000;
            const auto scan = nm_device_wifi_get_last_scan(NM_DEVICE_WIFI(dev));
            const Millis now = monotonic_ms();
            const Millis observed = scan >= 0 ? now - std::max<Millis>(0, boot_now - scan) : -1;
            const auto prior = st.scan_sent.find(device);
            if (!scan_due(allow_operations_, st.stopped, pending, now,
                          prior == st.scan_sent.end() ? -1 : prior->second, observed)) continue;
            Command c; c.kind = "auto_scan"; c.device_id = device;
            c.token.op_id = "auto-scan-" + std::to_string(++st.scan_sequence);
            c.token.request_seq = st.scan_sequence;
            st.silent_scan = true; st.scan_sent[device] = now;
            auto* job = st.job(c);
            nm_device_wifi_request_scan_async(NM_DEVICE_WIFI(dev), job->cancellable, State::finished, job);
            return;
        }
    }
public:
    ~NmAdapter() override {
        if (scan_timer) { g_source_destroy(scan_timer); g_source_unref(scan_timer); }
        real_client_live.store(false);
    }
    void start(GMainContext* context, bool allow_operations, Observe obs, Complete complete) override {
        s->context = context; s->observe = std::move(obs); s->complete = std::move(complete);
        allow_operations_ = allow_operations;
        s->initialize();
        scan_timer = g_timeout_source_new(10000);
        g_source_set_callback(scan_timer, [](gpointer p) -> gboolean {
            static_cast<NmAdapter*>(p)->auto_scan();
            return G_SOURCE_CONTINUE;
        }, this, nullptr);
        g_source_attach(scan_timer, context);
        s->fallback = g_timeout_source_new(5000);
        g_source_set_callback(s->fallback, [](gpointer p) -> gboolean {
            auto* state = static_cast<State*>(p);
            if (!state->stopped) { state->initialize(); state->emit(); }
            return G_SOURCE_CONTINUE;
        }, s.get(), nullptr);
        g_source_attach(s->fallback, context);
    }
    void cancel(const Token& token) override {
        const auto it = s->cancellations.find(token.op_id);
        if (it == s->cancellations.end() || !(it->second.token == token)) return;
        g_cancellable_cancel(it->second.value); g_object_unref(it->second.value); s->cancellations.erase(it);
        s->scan_waits.erase(token.op_id);
    }
    void execute(const Command& c, SecretBuffer secret) override {
        if (s->stopped) return;
        if (!allow_operations_) {
            s->complete({c.token, make_error(ErrorCode::PERMISSION_DENIED, c.kind), {}, false}); return;
        }
        if (!s->client || !nm_client_get_nm_running(s->client)) {
            s->complete({c.token, make_error(ErrorCode::DAEMON_UNAVAILABLE, c.kind), {}, false}); return;
        }
        if (c.kind == "forget") {
            auto* profile = c.profile_path.empty() ? nullptr :
                nm_client_get_connection_by_path(s->client, c.profile_path.c_str());
            if (!profile) { s->complete({c.token, make_error(ErrorCode::NETWORK_NOT_FOUND, c.kind), {}, false}); return; }
            auto* j = s->job(c);
            nm_remote_connection_delete_async(profile, j->cancellable, State::finished, j);
            return;
        }
        auto* d = nm_client_get_device_by_path(s->client, c.device_id.c_str());
        if (c.kind == "set_wifi_enabled") {
            auto* j = s->job(c);
            GVariant* value = g_variant_ref_sink(g_variant_new_boolean(c.enabled));
            nm_client_dbus_set_property(s->client, "/org/freedesktop/NetworkManager",
                "org.freedesktop.NetworkManager", "WirelessEnabled", value,
                10000, j->cancellable, State::finished, j); g_variant_unref(value); return;
        }
        if (!d || !nm_device_get_managed(d)) {
            s->complete({c.token, make_error(d ? ErrorCode::UNMANAGED_DEVICE : ErrorCode::NO_HARDWARE, c.kind), {}, false}); return;
        }
        if (c.kind == "disconnect") {
            auto* active = nm_device_get_active_connection(d);
            if (!active) { s->complete({c.token, {}, {}, false}); return; }
            auto* j = s->job(c);
            nm_client_deactivate_connection_async(s->client, active, j->cancellable, State::finished, j); return;
        }
        if (!NM_IS_DEVICE_WIFI(d)) {
            s->complete({c.token, make_error(ErrorCode::NO_HARDWARE, c.kind), {}, false}); return;
        }
        if (c.kind == "scan") {
            const auto prior = s->scan_sent.find(c.device_id);
            if (prior != s->scan_sent.end() && monotonic_ms() - prior->second < 10000) {
                s->complete({c.token, make_error(ErrorCode::BUSY, "scan"), {}, false}); return;
            }
            s->scan_sent[c.device_id] = monotonic_ms();
            s->scan_waits[c.token.op_id] = {c, nm_device_wifi_get_last_scan(NM_DEVICE_WIFI(d)), false};
            auto* j = s->job(c);
            nm_device_wifi_request_scan_async(NM_DEVICE_WIFI(d), j->cancellable, State::finished, j); return;
        }
        if (c.kind != "connect") {
            s->complete({c.token, make_error(ErrorCode::INTERNAL, c.kind), {}, false}); return;
        }
        auto* ap = nm_device_wifi_get_access_point_by_path(NM_DEVICE_WIFI(d), c.target.ap_path.c_str());
        if (!ap || str(nm_access_point_get_bssid(ap)) != c.target.bssid || security(ap) != c.security) {
            s->complete({c.token, make_error(ErrorCode::NETWORK_NOT_FOUND, "associating"), {}, false}); return;
        }
        // A saved profile with a stored secret is activated as-is: NM owns the secret,
        // so an empty secret here is valid and must be checked BEFORE the PSK validation.
        NMRemoteConnection* existing = !c.profile_path.empty() ?
            nm_client_get_connection_by_path(s->client, c.profile_path.c_str()) :
            saved_profile(s->client, c.target.ssid_bytes, c.security);
        if (c.known_profile && !existing) {
            s->complete({c.token, make_error(ErrorCode::NETWORK_NOT_FOUND, "associating"), {}, false}); return;
        }
        if (existing && profile_scope(NM_CONNECTION(existing)) == "foreign") {
            s->complete({c.token, make_error(ErrorCode::PERMISSION_DENIED, "authorization"), {}, false}); return;
        }
        if (profile_action(existing != nullptr, !secret.empty()) == ProfileAction::Activate) {
            auto* j = s->job(c); j->activate_only = true;
            j->save_profile = !nm_remote_connection_get_unsaved(existing);
            nm_client_activate_connection_async(s->client, NM_CONNECTION(existing), d,
                c.target.ap_path.empty() ? nullptr : c.target.ap_path.c_str(),
                j->cancellable, State::finished, j);
            return;
        }
        if (c.security != "open" && !valid_personal_secret(secret, c.security)) {
            s->complete({c.token, make_error(ErrorCode::SECRETS_REQUIRED, "secrets"), {}, false}); return;
        }
        // persist=disk is what makes reconnect/forget real; without SETTINGS_MODIFY_SYSTEM
        // the profile stays in memory and the result says so (profile_saved=false).
        GError* error = nullptr;
        NMConnection* connection = build_personal_profile(c, secret,
            existing ? NM_CONNECTION(existing) : nullptr, &error);
        secret.clear();
        if (!connection) {
            auto failure = from_gerror(error, "associating"); g_clear_error(&error);
            s->complete({c.token, failure, {}, false}); return;
        }
        const bool save = c.can_save_profile;
        if (existing) {
            auto* j = s->job(c); j->connection = connection; j->save_profile = save;
            j->profile = NM_REMOTE_CONNECTION(g_object_ref(existing)); j->updating = true;
            GVariant* settings = nm_connection_to_dbus(connection, NM_CONNECTION_SERIALIZE_ALL);
            GVariant* args = g_variant_ref_sink(g_variant_new_array(G_VARIANT_TYPE("{sv}"), nullptr, 0));
            nm_remote_connection_update2(existing, settings,
                save ? NM_SETTINGS_UPDATE2_FLAG_TO_DISK : NM_SETTINGS_UPDATE2_FLAG_IN_MEMORY,
                args, j->cancellable, State::finished, j);
            g_variant_unref(settings); g_variant_unref(args);
            return; // NEVER AddAndActivateConnection2 when a profile already exists
        }
        GVariantBuilder options; g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
        g_variant_builder_add(&options, "{sv}", "persist", g_variant_new_string(save ? "disk" : "memory"));
        auto* j = s->job(c); j->connection = connection; j->save_profile = save;
        GVariant* opts = g_variant_ref_sink(g_variant_builder_end(&options));
        nm_client_add_and_activate_connection2(s->client, connection, d, c.target.ap_path.c_str(),
            opts, j->cancellable, State::finished, j);
        g_variant_unref(opts);
    }
    void check_connectivity(const Token& token) override {
        if (s->stopped || !s->client || !allow_operations_) return;
        Command c; c.token = token; c.kind = "check";
        const auto it = s->cancellations.find(token.op_id);
        if (it == s->cancellations.end() || !(it->second.token == token)) return;
        c.device_id = it->second.device_id;
        auto* j = s->job(c);
        nm_client_check_connectivity_async(s->client, j->cancellable, State::finished, j);
    }
    void stop(std::function<void()> done) override {
        s->stopped = true; s->stop_done = std::move(done);
        if (scan_timer) { g_source_destroy(scan_timer); g_source_unref(scan_timer); scan_timer = nullptr; }
        if (s->fallback) { g_source_destroy(s->fallback); g_source_unref(s->fallback); s->fallback = nullptr; }
        if (s->idle) { g_source_destroy(s->idle); g_source_unref(s->idle); s->idle = nullptr; }
        s->unwatch();
        if (s->init_cancel) g_cancellable_cancel(s->init_cancel);
        for (const auto& c : s->cancellations) g_cancellable_cancel(c.second.value);
        s->maybe_stopped();
    }
};
}
std::unique_ptr<Adapter> make_nm_adapter() {
    bool expected = false;
    if (!real_client_live.compare_exchange_strong(expected, true))
        throw std::logic_error("Only one NMClient per process is supported");
    try { return std::make_unique<NmAdapter>(); }
    catch (...) { real_client_live.store(false); throw; }
}
} // namespace nigor::network::detail
