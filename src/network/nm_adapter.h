#pragma once
#include "net_client.h"
#include <gio/gio.h>
// nm-errors.h in the installed 1.58.1 headers lacks C linkage guards.
extern "C" {
#include <NetworkManager.h>
}

namespace nigor::network::detail {
struct Token {
    std::string op_id;
    std::uint64_t generation = 0, request_seq = 0;
    bool operator==(const Token& b) const {
        return op_id == b.op_id && generation == b.generation && request_seq == b.request_seq;
    }
};
struct Command {
    Token token;
    std::string kind, device_id;
    ConnectTarget target;
    std::string security;
    bool enabled = false;
    std::string profile_path;        // "forget"
    bool known_profile = false;      // profile exists; does NOT imply NM has a secret
    bool can_save_profile = false;   // selected own/system policy permits disk persistence
};
struct Result {
    Token token;
    std::optional<Error> error;
    std::string active_path;
    bool connectivity_checked = false;
    bool scan_completed = false;
    bool profile_saved = true;
    std::string checked_device = {}, connectivity = "unknown";
    Millis checked_ms = 0;
};
class Adapter {
public:
    using Observe = std::function<void(Snapshot)>;
    using Complete = std::function<void(Result)>;
    virtual ~Adapter() = default;
    // allow_operations=false: only read the daemon; no scan, no writes, no secrets.
    virtual void start(GMainContext*, bool allow_operations, Observe, Complete) = 0;
    virtual void execute(const Command&, SecretBuffer) = 0;
    virtual void check_connectivity(const Token&) = 0;
    virtual void cancel(const Token&) = 0;
    // Must cancel outstanding calls and invoke done only after their callbacks drain.
    virtual void stop(std::function<void()> done) = 0;
};
std::unique_ptr<Adapter> make_nm_adapter();
Error from_nm_reason(unsigned reason, const std::string& stage);
Error from_gerror(const GError*, const std::string& stage);
std::string connectivity_name(NMConnectivityState);
std::optional<Error> validate_target(const Snapshot&, ConnectTarget&, std::string& security);
bool valid_personal_secret(const SecretBuffer&, const std::string& security);
// Pure/local helpers shared by production paths and offline adapter tests.
std::string profile_scope(NMConnection*);
NMConnection* build_personal_profile(const Command&, const SecretBuffer&,
                                     NMConnection* existing, GError**);
enum class ProfileAction { Add, Activate, Update };
ProfileAction profile_action(bool existing, bool secret_supplied);
bool scan_due(bool allowed, bool stopped, bool pending, Millis now, Millis last_sent,
              Millis last_observed);
} // namespace nigor::network::detail
