// src/tools/builtins/net_policy.hpp — which hosts web_fetch may talk to.
//
// Checked for the URL the model chose and again for every redirect, like the
// allowed_hosts of a sandboxed agent. Addresses
// are checked on the socket about to be opened, so a name that resolves to one
// address for the check and another for the connection gains nothing.
//
// Default: everything except link-local (169.254.0.0/16 and fe80::/10, where
// clouds keep their credentials endpoint). Local services stay reachable,
// because that is what this machine is for. LEVIATHAN_NET_POLICY_FILE names a
// JSON file that tightens it:
//   {"allow_domains": [], "deny_domains": ["evil.com"], "block_private_ranges": true}
#pragma once

#include <sys/socket.h>

#include <string>
#include <vector>

namespace leviathan::tools::builtins::net {

struct Policy {
    std::vector<std::string> allow_domains;  // empty: all
    std::vector<std::string> deny_domains;   // "evil.com" also covers "x.evil.com"
    bool block_private_ranges = false;       // loopback, RFC 1918, CGNAT, ULA
    int max_redirects = 5;
    std::string broken;  // the policy file can't be read: nothing is allowed

    static const Policy& global();
    static Policy fromFile(const std::string& path);
};

// Why this URL is refused, or "".
std::string refuseUrl(const std::string& url, const Policy& policy);
// Is the URL's host one of these, or below one? "*" is any host.
bool hostIn(const std::string& url, const std::vector<std::string>& hosts);
// Why this address is refused, or "".
std::string refuseAddress(const sockaddr* addr, const Policy& policy);

}  // namespace leviathan::tools::builtins::net
