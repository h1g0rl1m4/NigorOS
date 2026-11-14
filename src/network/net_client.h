#pragma once
// Network Flow remediation contract v2. C++17, no X11 dependencies.
// Observation/deadline times are monotonic ms; known.last_used_ms is Unix epoch ms.
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace nigor::network {
using Millis = std::int64_t;
Millis monotonic_ms();
enum class ErrorCode {
    NO_HARDWARE, RADIO_DISABLED, HARDWARE_BLOCKED, UNMANAGED_DEVICE,
    DAEMON_UNAVAILABLE, PERMISSION_DENIED, AUTHENTICATION_REQUIRED,
    SECRETS_REQUIRED, AUTH_FAILED, PROFILE_INVALID, NETWORK_NOT_FOUND,
    SCAN_FAILED, ASSOCIATION_FAILED, DHCP_FAILED, IP_CONFIG_FAILED, DNS_FAILED, NO_DEFAULT_ROUTE,
    CAPTIVE_PORTAL, CONNECTIVITY_LIMITED, TIMEOUT, BUSY, CANCELLED, INTERNAL
};
const char* name(ErrorCode);
struct Error {
    ErrorCode code = ErrorCode::INTERNAL;
    std::string message, stage, detail;
    bool retryable = false;
};
Error make_error(ErrorCode, std::string stage = {}, std::string detail = {});
struct Backend {
    bool ready = false, daemon_running = false;
    std::string version, bus_owner;
    std::optional<Error> last_error;
    Millis observed_ms = 0;
};
struct Permissions {
    std::string can_scan = "unknown", can_toggle_wifi = "unknown";
    std::string can_activate = "unknown", can_modify_profile = "unknown";
    // System-wide profiles (persist=disk) need this; without it the backend saves
    // the profile in memory and reports profile_saved=false instead of lying.
    std::string can_modify_system = "unknown";
    Millis observed_ms = 0;
};
struct Radio {
    unsigned wifi_device_count = 0;
    bool wifi_present = false, software_enabled = false;
    std::string hardware_enabled = "unknown", blocked = "unknown";
    // Read from /sys/class/rfkill (read-only). Only meaningful with a Wi-Fi device.
    bool rfkill_soft = false, rfkill_hard = false;
    Millis observed_ms = 0;
};
struct Device {
    std::string id, ifname, kind = "unknown", state = "unknown";
    bool managed = false, carrier = false, default4 = false;
    int state_reason = -1;
    std::string active_connection_id, active_connection_path;
    std::vector<std::string> ip4, ip6;
    std::string gateway4;
    std::optional<std::int64_t> metric;
    Millis observed_ms = 0;
};
struct Network {
    std::string device_id, ap_path, bssid;
    std::vector<std::uint8_t> ssid_bytes;
    std::string display_name, security = "unknown";
    std::optional<unsigned> signal;
    bool active = false, known = false;
    unsigned frequency_mhz = 0;          // 0 when NM does not report it
    std::string band;                    // "2.4" | "5" | "6" | ""
    Millis observed_ms = 0;
};
// Saved profile owned by NetworkManager (source of truth). No secret material.
struct KnownNetwork {
    std::string profile_path, uuid, ssid_display, security = "unknown";
    std::vector<std::uint8_t> ssid_bytes;
    bool autoconnect = false;
    Millis last_used_ms = 0;
    std::string scope = "system"; // own | system | foreign; NM still enforces polkit
    bool profile_saved = false; // observed disk persistence, not just profile existence
};
struct Scan {
    std::optional<std::string> op_id;
    std::string state = "unavailable";
    std::optional<Millis> last_scan_ms;
    Millis observed_ms = 0;
};
struct Wifi {
    Scan scan;
    std::vector<Network> networks;
    std::vector<KnownNetwork> known;
    Millis observed_ms = 0;
};
struct Active {
    std::string connection_id, uuid, type, device_id;
    bool primary = false, default4 = false, default6 = false;
    Millis observed_ms = 0;
};
struct Connectivity {
    std::string nm = "unknown", ipv4 = "unknown", ipv6 = "unknown", source = "nm";
    Millis checked_ms = 0, observed_ms = 0;
};
struct Operation {
    std::string op_id, kind, target, device_id;
    std::string stage = "requested", state = "REQUESTED";
    Millis started_ms = 0, deadline_ms = 0;
    // false: connected, but the profile stayed in memory (no system authorisation).
    bool profile_saved = true;
    std::optional<Error> error;
    std::string ssid = {}; // display label; never substitute it for ConnectTarget.ssid_bytes
};
struct Snapshot {
    unsigned schema = 1;
    std::uint64_t generation = 0, seq = 0;
    Millis observed_ms = 0;
    bool stale = true;
    Backend backend;
    Permissions permissions;
    Radio radio;
    std::vector<Device> devices;
    Wifi wifi;
    Active active;
    Connectivity connectivity;
    std::vector<Operation> operations;
    struct Errors { std::optional<Error> last; } errors;
};
using SnapshotPtr = std::shared_ptr<const Snapshot>;
std::string to_json(const Snapshot&);
// "CONFIRMING" explicitly represents stale/unknown; never maps it to CONNECTED.
std::string ui_state(const Snapshot&, Millis now, Millis freshness_ms = 15000);
std::string principal_connectivity(const Snapshot&);
bool terminal(const Operation&);
struct Event {
    std::string type, op_id, stage, state;
    std::uint64_t generation = 0, seq = 0;
};
// Move-only, wiped on clear/destruction. Do not convert to logging/JSON strings.
class SecretBuffer {
public:
    SecretBuffer() = default;
    explicit SecretBuffer(std::vector<std::uint8_t>);
    explicit SecretBuffer(std::size_t size);
    void assign(const std::uint8_t*, std::size_t);
    void assign(const std::string&);
    bool empty() const noexcept { return bytes_.empty(); }
    SecretBuffer terminated() const; // allocate final size before copying; no realloc of secret
    SecretBuffer(SecretBuffer&&) noexcept;
    SecretBuffer& operator=(SecretBuffer&&) noexcept;
    SecretBuffer(const SecretBuffer&) = delete;
    SecretBuffer& operator=(const SecretBuffer&) = delete;
    ~SecretBuffer();
    const std::vector<std::uint8_t>& bytes() const { return bytes_; }
    void clear() noexcept;
private:
    std::vector<std::uint8_t> bytes_;
};
struct SecretRequest {
    std::string op_id, device_id, display_name, security;
    std::uint64_t generation = 0;
};
class SecretProvider {
public:
    using Reply = std::function<void(SecretBuffer, bool cancelled)>;
    virtual ~SecretProvider() = default;
    // Called by tick on consumer thread. Must return promptly; reply may be async.
    // Personal PSK only; provider owns/wipes any pending buffer. No secret in snapshots.
    // NM stores the secret only when the selected profile policy explicitly persists it.
    virtual void request(const SecretRequest&, Reply) = 0;
    virtual void cancel(const std::string& /*op_id*/) {}
};
struct ConnectTarget {
    std::string device_id, ap_path, bssid;
    std::vector<std::uint8_t> ssid_bytes;
    // false: join by SSID and let NM roam between APs of that SSID.
    bool pin_bssid = false;
    // true: the caller already holds a password (retry after a failure), so the
    // backend must ask the provider instead of activating a saved secret blindly.
    bool secret_supplied = false;
};
struct Options {
    // Explicit opt-in by future UI. --status and default clients are read-only.
    bool allow_operations = false;
    Millis operation_timeout_ms = 30000, scan_interval_ms = 10000;
    Millis freshness_ms = 15000;
};
namespace detail { class Adapter; }
class Client {
public:
    explicit Client(Options = {});
    // Injection seam for deterministic tests; adapter runs exclusively on worker.
    Client(Options, std::unique_ptr<detail::Adapter>);
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;
    int wakeup_fd() const noexcept;
    bool tick(); // try-lock + drain only; never D-Bus, sleep or join.
    SnapshotPtr snapshot() const; // O(1), thread-safe immutable shared ownership.
    std::vector<Event> take_events(); // consumer thread only, after tick.
    void set_secret_provider(std::shared_ptr<SecretProvider>); // consumer only.
    std::string scan(std::string device_id);
    std::string connect(ConnectTarget);
    std::string disconnect(std::string device_id);
    std::string set_wifi_enabled(bool);
    // Deletes a saved NM profile by its D-Bus path (nm settings). Irreversible.
    std::string forget(std::string profile_path);
    void cancel(std::string op_id); // local waiting only; never implicit disconnect.
private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};
} // namespace nigor::network
