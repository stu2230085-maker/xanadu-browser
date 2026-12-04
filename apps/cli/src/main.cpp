#include <xanadu/net/fetcher.hpp>
#include <xanadu/net/uri.hpp>
#include <xanadu/privacy/privacy_manager.hpp>

#include <iostream>
#include <memory>
#include <string>
#include <string_view>

namespace {

void print_usage() {
    std::cerr << "Usage: xanadu-cli [--tor <socks5h://host:port>] [--tor-only] [--no-tracker-block] <uri>\n";
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        print_usage();
        return 1;
    }

    xanadu::privacy::TorPolicyConfig policy_cfg;
    policy_cfg.mode = xanadu::privacy::RoutingMode::AutoOnion;
    bool tracker_blocking = true;
    std::string target_uri;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--tor" && i + 1 < argc) {
            const auto ep = xanadu::privacy::Socks5hEndpoint::parse(argv[++i]);
            if (ep.is_err()) {
                std::cerr << "Error: --tor requires a valid socks5h://host:port endpoint (plain socks5:// is rejected to prevent DNS leaks).\n";
                return 2;
            }
            policy_cfg.tor_proxy = ep.value();
        } else if (arg == "--tor-only") {
            policy_cfg.mode = xanadu::privacy::RoutingMode::TorOnly;
        } else if (arg == "--no-tracker-block") {
            tracker_blocking = false;
        } else if (arg == "-h" || arg == "--help") {
            print_usage();
            return 0;
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "Unknown option: " << arg << "\n";
            print_usage();
            return 1;
        } else {
            target_uri = std::string(arg);
        }
    }

    if (target_uri.empty()) {
        print_usage();
        return 1;
    }

    xanadu::net::CurlGlobalGuard curl_guard;

    auto parsed = xanadu::net::parse_uri(target_uri);
    if (parsed.is_err()) {
        std::cerr << "Invalid URI: " << target_uri << "\n";
        return 2;
    }

    auto privacy_mgr = std::make_shared<xanadu::privacy::PrivacyManager>(
        policy_cfg, xanadu::privacy::TorControlConfig{}, tracker_blocking);
    privacy_mgr->set_tracker_blocking_enabled(tracker_blocking);

    xanadu::net::Fetcher fetcher(xanadu::net::FetchOptions{}, privacy_mgr);
    auto res = fetcher.fetch(parsed.value());
    if (res.is_err()) {
        std::cerr << "Fetch failed: " << res.error().message
                  << " (code=" << res.error().os_or_curl_code << ")\n";
        return 3;
    }

    const auto& resp = res.value();
    std::cout << "Final URI: " << resp.final_uri.canonical_str() << "\n"
              << "Status:    " << resp.status_code << "\n"
              << "MIME:      " << resp.mime_type << "\n"
              << "Charset:   " << (resp.header_charset.empty() ? "(none)" : resp.header_charset) << "\n"
              << "Bytes:     " << resp.raw_bytes.size() << "\n"
              << "UTF-8 OK:  " << (resp.is_valid_utf8 ? "true" : "false") << "\n"
              << "Via Tor:   " << (resp.routed_via_tor ? "true" : "false")
              << " (epoch=" << resp.tor_isolation_epoch << ")\n";
    return 0;
}
