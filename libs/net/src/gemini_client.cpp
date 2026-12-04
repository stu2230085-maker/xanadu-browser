#include <xanadu/net/gemini_transport.hpp>

#include <xanadu/foundation/base64.hpp>
#include <xanadu/foundation/crypto_sha256.hpp>

#include <curl/curl.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstring>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#else
#include <cerrno>
#include <poll.h>
#endif

namespace xanadu::net {

namespace {

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string_view trim_ascii(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

void parse_gemini_mime(std::string_view meta, std::string& out_mime, std::string& out_charset) {
    out_mime = "text/gemini";
    out_charset = "utf-8";
    meta = trim_ascii(meta);
    if (meta.empty()) return;

    const auto semi = meta.find(';');
    const auto mime_part = trim_ascii(meta.substr(0, semi));
    if (!mime_part.empty()) {
        out_mime = to_lower_ascii(mime_part);
    }
    if (semi == std::string_view::npos) return;

    std::string_view params = meta.substr(semi + 1);
    while (!params.empty()) {
        const auto next = params.find(';');
        const auto part = trim_ascii(params.substr(0, next));
        if (const auto eq = part.find('='); eq != std::string_view::npos) {
            if (to_lower_ascii(trim_ascii(part.substr(0, eq))) == "charset") {
                std::string_view val = trim_ascii(part.substr(eq + 1));
                if (val.size() >= 2 && ((val.front() == '"' && val.back() == '"') ||
                                        (val.front() == '\'' && val.back() == '\''))) {
                    val = val.substr(1, val.size() - 2);
                }
                if (!val.empty()) {
                    out_charset = std::string(val);
                }
            }
        }
        if (next == std::string_view::npos) break;
        params = params.substr(next + 1);
    }
}

int wait_curl_socket(curl_socket_t sockfd, bool for_write, int timeout_ms) noexcept {
    if (sockfd == CURL_SOCKET_BAD) return -1;
#if defined(_WIN32)
    WSAPOLLFD pfd{};
    pfd.fd = sockfd;
    pfd.events = for_write ? POLLOUT : POLLIN;
    return ::WSAPoll(&pfd, 1, timeout_ms);
#else
    struct pollfd pfd{};
    pfd.fd = sockfd;
    pfd.events = for_write ? POLLOUT : POLLIN;
    int rc = -1;
    do {
        rc = ::poll(&pfd, 1, timeout_ms);
    } while (rc < 0 && errno == EINTR);
    return rc;
#endif
}

// Production TLS transport using libcurl CURLOPT_CONNECT_ONLY + CURLOPT_CERTINFO.
// Works identically on Windows Schannel and Linux OpenSSL with zero extra dependencies
// and inherits socks5h:// + IsolateSOCKSAuth automatically.
class CurlGeminiTransport final : public IGeminiTransport {
public:
    CurlGeminiTransport() = default;
    ~CurlGeminiTransport() override { close(); }

    Result<GeminiPeerCert, NetError> connect_tls(
        const GeminiConnectConfig& cfg,
        std::stop_token stop_token) override {
        close();
        if (stop_token.stop_requested()) {
            return make_err(NetError{NetErrorKind::Cancelled, "Gemini connect cancelled", 0, std::nullopt});
        }

        curl_ = curl_easy_init();
        if (curl_ == nullptr) {
            return make_err(NetError{NetErrorKind::InternalError, "Failed to initialize CURL handle", 0, std::nullopt});
        }

        const std::string connect_url =
            "https://" + cfg.host + ":" + std::to_string(cfg.port) + "/";
        curl_easy_setopt(curl_, CURLOPT_URL, connect_url.c_str());
        curl_easy_setopt(curl_, CURLOPT_CONNECT_ONLY, 1L);
        curl_easy_setopt(curl_, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl_, CURLOPT_FRESH_CONNECT, 1L);
        curl_easy_setopt(curl_, CURLOPT_FORBID_REUSE, 1L);
        curl_easy_setopt(curl_, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(cfg.connect_timeout_ms));
        curl_easy_setopt(curl_, CURLOPT_TIMEOUT_MS, static_cast<long>(cfg.total_timeout_ms));

        // Gemini relies on self-signed certs + TOFU pinning rather than WebPKI CAs.
        curl_easy_setopt(curl_, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl_, CURLOPT_SSL_VERIFYHOST, 0L);
        curl_easy_setopt(curl_, CURLOPT_CERTINFO, 1L);
        curl_easy_setopt(curl_, CURLOPT_SSL_ENABLE_ALPN, 0L);
        curl_easy_setopt(curl_, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);

        std::string proxy_url;
        const bool via_tor = cfg.proxy.has_value();
        if (via_tor) {
            proxy_url = cfg.proxy->canonical_url();
            curl_easy_setopt(curl_, CURLOPT_PROXY, proxy_url.c_str());
            curl_easy_setopt(curl_, CURLOPT_PROXYTYPE, CURLPROXY_SOCKS5_HOSTNAME);
            curl_easy_setopt(curl_, CURLOPT_PROXYUSERNAME, cfg.socks_username.c_str());
            curl_easy_setopt(curl_, CURLOPT_PROXYPASSWORD, cfg.socks_password.c_str());
            curl_easy_setopt(curl_, CURLOPT_DNS_CACHE_TIMEOUT, 0L);
        }

        const CURLcode rc = curl_easy_perform(curl_);
        if (rc != CURLE_OK) {
            NetErrorKind kind = NetErrorKind::ConnectionFailed;
            if (via_tor && (rc == CURLE_COULDNT_CONNECT || rc == CURLE_COULDNT_RESOLVE_PROXY ||
                            rc == CURLE_PROXY || rc == CURLE_RECV_ERROR || rc == CURLE_GOT_NOTHING)) {
                kind = NetErrorKind::TorProxyUnavailable;
            } else if (rc == CURLE_OPERATION_TIMEDOUT) {
                kind = NetErrorKind::Timeout;
            } else if (rc == CURLE_SSL_CONNECT_ERROR) {
                kind = NetErrorKind::TlsError;
            }
            close();
            return make_err(NetError{kind, curl_easy_strerror(rc), static_cast<int>(rc), std::nullopt});
        }

        curl_easy_getinfo(curl_, CURLINFO_ACTIVESOCKET, &sockfd_);

        struct curl_certinfo* ci = nullptr;
        GeminiPeerCert cert;
        if (curl_easy_getinfo(curl_, CURLINFO_CERTINFO, &ci) == CURLE_OK &&
            ci != nullptr && ci->num_of_certs > 0 && ci->certinfo != nullptr) {
            std::string fallback_meta;
            for (struct curl_slist* item = ci->certinfo[0]; item != nullptr; item = item->next) {
                if (item->data == nullptr) continue;
                const std::string_view line(item->data);
                if (line.starts_with("Cert:")) {
                    if (auto der = foundation::extract_pem_certificate_der(line); der.has_value()) {
                        cert.fingerprint_sha256 = foundation::crypto::to_hex_lower(
                            foundation::crypto::sha256(*der));
                    }
                } else if (line.starts_with("Subject:")) {
                    cert.subject = std::string(trim_ascii(line.substr(8)));
                    fallback_meta.append(line);
                    fallback_meta.push_back('\n');
                } else if (line.starts_with("Expire date:")) {
                    cert.expires_at = std::string(trim_ascii(line.substr(12)));
                    fallback_meta.append(line);
                    fallback_meta.push_back('\n');
                } else if (line.starts_with("Serial Number:") || line.starts_with("Public Key:") ||
                           line.starts_with("Signature:")) {
                    fallback_meta.append(line);
                    fallback_meta.push_back('\n');
                }
            }
            if (cert.fingerprint_sha256.empty() && !fallback_meta.empty()) {
                cert.fingerprint_sha256 = foundation::crypto::to_hex_lower(
                    foundation::crypto::sha256(fallback_meta));
            }
        }

        if (cert.fingerprint_sha256.empty()) {
            close();
            return make_err(NetError{
                NetErrorKind::TlsError,
                "Failed to extract peer certificate fingerprint for Gemini TOFU",
                0,
                std::nullopt});
        }
        return cert;
    }

    Result<std::monostate, NetError> send_all(
        std::string_view payload,
        std::uint32_t timeout_ms,
        std::stop_token stop_token) override {
        if (curl_ == nullptr) {
            return make_err(NetError{NetErrorKind::ConnectionFailed, "Gemini socket not connected", 0, std::nullopt});
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        std::size_t sent_total = 0;

        while (sent_total < payload.size()) {
            if (stop_token.stop_requested()) {
                return make_err(NetError{NetErrorKind::Cancelled, "Gemini send cancelled", 0, std::nullopt});
            }
            std::size_t n = 0;
            const CURLcode rc = curl_easy_send(
                curl_, payload.data() + sent_total, payload.size() - sent_total, &n);
            if (rc == CURLE_OK) {
                sent_total += n;
                continue;
            }
            if (rc == CURLE_AGAIN) {
                const auto now = std::chrono::steady_clock::now();
                if (now >= deadline) {
                    return make_err(NetError{NetErrorKind::Timeout, "Gemini send timed out", 0, std::nullopt});
                }
                const int wait_ms = static_cast<int>(std::min<std::int64_t>(
                    200, std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count()));
                (void)wait_curl_socket(sockfd_, true, std::max(1, wait_ms));
                continue;
            }
            return make_err(NetError{NetErrorKind::ConnectionFailed, curl_easy_strerror(rc), static_cast<int>(rc), std::nullopt});
        }
        return std::monostate{};
    }

    Result<std::vector<std::uint8_t>, NetError> recv_all(
        std::size_t max_bytes,
        std::uint32_t timeout_ms,
        std::stop_token stop_token) override {
        if (curl_ == nullptr) {
            return make_err(NetError{NetErrorKind::ConnectionFailed, "Gemini socket not connected", 0, std::nullopt});
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        std::vector<std::uint8_t> out;
        std::array<char, 8192> chunk{};

        while (true) {
            if (stop_token.stop_requested()) {
                return make_err(NetError{NetErrorKind::Cancelled, "Gemini recv cancelled", 0, std::nullopt});
            }
            std::size_t n = 0;
            const CURLcode rc = curl_easy_recv(curl_, chunk.data(), chunk.size(), &n);
            if (rc == CURLE_OK) {
                if (n == 0) {
                    break; // Clean TLS close_notify EOF
                }
                if (out.size() + n > max_bytes) {
                    return make_err(NetError{NetErrorKind::ResponseTooLarge, "Gemini response exceeded max_body_bytes", 0, std::nullopt});
                }
                const auto* raw = reinterpret_cast<const std::uint8_t*>(chunk.data());
                out.insert(out.end(), raw, raw + n);
                continue;
            }
            if (rc == CURLE_AGAIN) {
                const auto now = std::chrono::steady_clock::now();
                if (now >= deadline) {
                    return make_err(NetError{NetErrorKind::Timeout, "Gemini recv timed out", 0, std::nullopt});
                }
                const int wait_ms = static_cast<int>(std::min<std::int64_t>(
                    200, std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count()));
                (void)wait_curl_socket(sockfd_, false, std::max(1, wait_ms));
                continue;
            }
            // Some Gemini servers close TCP right after body without TLS close_notify.
            if (!out.empty() && (rc == CURLE_RECV_ERROR || rc == CURLE_GOT_NOTHING)) {
                break;
            }
            return make_err(NetError{NetErrorKind::ConnectionFailed, curl_easy_strerror(rc), static_cast<int>(rc), std::nullopt});
        }
        return out;
    }

    void close() noexcept override {
        if (curl_ != nullptr) {
            curl_easy_cleanup(curl_);
            curl_ = nullptr;
        }
        sockfd_ = CURL_SOCKET_BAD;
    }

private:
    CURL* curl_{nullptr};
    curl_socket_t sockfd_{CURL_SOCKET_BAD};
};

} // namespace

GeminiClient::GeminiClient(
    std::shared_ptr<privacy::PrivacyManager> privacy_mgr,
    std::shared_ptr<TofuCertStore> tofu_store,
    TransportFactory transport_factory)
    : privacy_mgr_(std::move(privacy_mgr)),
      tofu_store_(std::move(tofu_store)),
      transport_factory_(std::move(transport_factory)) {}

std::unique_ptr<IGeminiTransport> GeminiClient::create_curl_transport() {
    return std::make_unique<CurlGeminiTransport>();
}

Result<FetchResponse, NetError> GeminiClient::fetch(
    const ParsedUri& uri,
    const FetchOptions& opts,
    std::stop_token stop_token) {

    ParsedUri current_uri = uri;
    const int max_hops = std::max(0, opts.max_redirects);

    for (int hop = 0; hop <= max_hops; ++hop) {
        if (stop_token.stop_requested()) {
            return make_err(NetError{NetErrorKind::Cancelled, "Gemini fetch cancelled", 0, std::nullopt});
        }
        if (current_uri.scheme != Scheme::Gemini) {
            return make_err(NetError{NetErrorKind::InvalidUri, "Expected gemini:// URI", 0, std::nullopt});
        }

        const std::string request_uri = current_uri.canonical_str(false);
        if (request_uri.size() > 1024) {
            return make_err(NetError{NetErrorKind::InvalidUri, "Gemini request URI exceeds 1024-byte limit", 0, std::nullopt});
        }

        // 1. Evaluate Tor/privacy routing BEFORE opening any TLS socket
        privacy::RouteDecision decision;
        if (privacy_mgr_) {
            privacy::IsolationContext iso_ctx = opts.isolation;
            if (iso_ctx.first_party_domain.empty()) {
                iso_ctx.first_party_domain = current_uri.host;
            }
            decision = privacy_mgr_->evaluate_request("gemini", current_uri.host, iso_ctx);
        } else if (privacy::is_onion_host(current_uri.host)) {
            return make_err(NetError{
                NetErrorKind::OnionRequiresTor,
                "Fail-Closed: .onion Gemini capsule requires Tor socks5h:// proxy",
                0,
                std::nullopt});
        }

        if (decision.action == privacy::RouteAction::BlockTracker) {
            return make_err(NetError{NetErrorKind::TrackerBlocked, decision.block_reason, 0, std::nullopt});
        }
        if (decision.action == privacy::RouteAction::BlockFailClosed) {
            const NetErrorKind kind = privacy::is_onion_host(current_uri.host)
                ? NetErrorKind::OnionRequiresTor
                : NetErrorKind::TorProxyUnavailable;
            return make_err(NetError{kind, decision.block_reason, 0, std::nullopt});
        }

        const bool routed_via_tor = (decision.action == privacy::RouteAction::ProxySocks5h);
        if (routed_via_tor && !decision.proxy.has_value()) {
            return make_err(NetError{
                NetErrorKind::TorProxyUnavailable,
                "Fail-Closed: Tor proxy endpoint is not configured",
                0,
                std::nullopt});
        }

        // 2. Establish TLS connection (with SNI, and via socks5h:// if Tor)
        auto transport = transport_factory_ ? transport_factory_() : create_curl_transport();
        GeminiConnectConfig conn_cfg;
        conn_cfg.host = current_uri.host;
        conn_cfg.port = (current_uri.port != 0) ? current_uri.port : default_port(Scheme::Gemini);
        conn_cfg.connect_timeout_ms = opts.connect_timeout_ms;
        conn_cfg.total_timeout_ms = opts.total_timeout_ms;
        if (routed_via_tor) {
            conn_cfg.proxy = decision.proxy;
            conn_cfg.socks_username = decision.socks_username;
            conn_cfg.socks_password = decision.socks_password;
        }

        auto cert_res = transport->connect_tls(conn_cfg, stop_token);
        if (cert_res.is_err()) {
            return make_err(cert_res.error());
        }
        const GeminiPeerCert& peer_cert = cert_res.value();

        // 3. CRITICAL SECURITY INVARIANT: Verify TOFU pin BEFORE sending the Gemini URI!
        if (tofu_store_) {
            privacy::DocumentPrivacyContext priv_ctx;
            priv_ctx.canonical_uri = request_uri;
            priv_ctx.host = current_uri.host;
            priv_ctx.routed_via_tor = routed_via_tor;
            priv_ctx.ephemeral_tor_session = routed_via_tor || privacy::is_onion_host(current_uri.host);
            priv_ctx.user_opted_in_tor_persistence = opts.user_opted_in_tor_persistence;

            auto tofu_res = tofu_store_->verify_or_pin(
                current_uri.host,
                conn_cfg.port,
                peer_cert.fingerprint_sha256,
                peer_cert.subject,
                peer_cert.expires_at,
                priv_ctx);
            if (tofu_res.is_err()) {
                transport->close();
                return make_err(NetError{NetErrorKind::InternalError, "TOFU certificate store error", 0, std::nullopt});
            }
            if (tofu_res.value().status == TofuStatus::Mismatch) {
                // Close immediately without ever calling send_all()!
                transport->close();
                return make_err(NetError{
                    NetErrorKind::GeminiTofuMismatch,
                    "Gemini TOFU certificate mismatch for " + current_uri.host + ":" + std::to_string(conn_cfg.port),
                    0,
                    tofu_res.value()});
            }
        }

        // 4. Send "<URI>\r\n" and read response
        const std::string wire_req = request_uri + "\r\n";
        if (auto s = transport->send_all(wire_req, opts.total_timeout_ms, stop_token); s.is_err()) {
            transport->close();
            return make_err(s.error());
        }

        // Allow header (up to 1029 bytes) + max_body_bytes
        auto raw_res = transport->recv_all(opts.max_body_bytes + 2048, opts.total_timeout_ms, stop_token);
        transport->close();
        if (raw_res.is_err()) {
            return make_err(raw_res.error());
        }
        const auto& raw = raw_res.value();

        // 5. Parse Gemini header: <2-digit STATUS><SPACE><META>\r\n
        std::size_t crlf = std::string::npos;
        for (std::size_t i = 0; i + 1 < raw.size() && i < 1032; ++i) {
            if (raw[i] == '\r' && raw[i + 1] == '\n') {
                crlf = i;
                break;
            }
        }
        if (crlf == std::string::npos || crlf < 2 ||
            !std::isdigit(raw[0]) || !std::isdigit(raw[1])) {
            return make_err(NetError{NetErrorKind::GeminiProtocolError, "Malformed Gemini response header", 0, std::nullopt});
        }
        if (crlf > 2 && raw[2] != ' ' && raw[2] != '\t') {
            return make_err(NetError{NetErrorKind::GeminiProtocolError, "Malformed Gemini header separator", 0, std::nullopt});
        }

        const int status = (raw[0] - '0') * 10 + (raw[1] - '0');
        std::string meta;
        if (crlf > 3) {
            meta.assign(reinterpret_cast<const char*>(raw.data() + 3), crlf - 3);
        }
        const std::size_t body_start = crlf + 2;

        // Status 10-19: Input / Sensitive Input
        if (status >= 10 && status <= 19) {
            FetchResponse resp;
            resp.final_uri = current_uri;
            resp.status_code = status;
            resp.mime_type = "application/x-gemini-input";
            resp.gemini_meta = meta;
            resp.routed_via_tor = routed_via_tor;
            resp.tor_isolation_epoch = decision.isolation_epoch;
            resp.is_valid_utf8 = true;
            return resp;
        }

        // Status 20-29: Success
        if (status >= 20 && status <= 29) {
            FetchResponse resp;
            resp.final_uri = current_uri;
            resp.status_code = status;
            resp.gemini_meta = meta;
            parse_gemini_mime(meta, resp.mime_type, resp.header_charset);
            resp.routed_via_tor = routed_via_tor;
            resp.tor_isolation_epoch = decision.isolation_epoch;

            if (body_start < raw.size()) {
                const std::size_t body_len = raw.size() - body_start;
                if (body_len > opts.max_body_bytes) {
                    return make_err(NetError{NetErrorKind::ResponseTooLarge, "Gemini body exceeded max_body_bytes", 0, std::nullopt});
                }
                resp.raw_bytes.assign(raw.begin() + static_cast<std::ptrdiff_t>(body_start), raw.end());
            }

            if (opts.reject_binary_content && Fetcher::looks_like_binary(resp.raw_bytes)) {
                return make_err(NetError{NetErrorKind::UnsupportedBinaryContent, "Binary Gemini response rejected", 0, std::nullopt});
            }
            resp.is_valid_utf8 = Fetcher::is_valid_utf8_bytes(resp.raw_bytes);
            return resp;
        }

        // Status 30-39: Redirect (Temporary / Permanent)
        if (status >= 30 && status <= 39) {
            if (hop == max_hops) {
                return make_err(NetError{NetErrorKind::HttpError, "Too many Gemini redirects", status, std::nullopt});
            }
            auto next_res = resolve_uri(current_uri, meta);
            if (next_res.is_err()) {
                return make_err(NetError{NetErrorKind::InvalidUri, "Invalid Gemini redirect target", status, std::nullopt});
            }
            const ParsedUri& next_uri = next_res.value();

            Result<std::monostate, privacy::PrivacyError> check{std::monostate{}};
            if (privacy_mgr_) {
                check = privacy_mgr_->validate_redirect(
                    "gemini", current_uri.host, scheme_name(next_uri.scheme), next_uri.host, routed_via_tor);
            } else {
                privacy::TorPolicyEngine def_pol;
                check = def_pol.validate_redirect(
                    "gemini", current_uri.host, scheme_name(next_uri.scheme), next_uri.host, routed_via_tor);
            }

            if (check.is_err()) {
                switch (check.error()) {
                    case privacy::PrivacyError::CrossBoundaryRedirectBlocked:
                        return make_err(NetError{
                            NetErrorKind::CrossBoundaryRedirectBlocked,
                            "Blocked cross-boundary clearnet <-> .onion Gemini redirect",
                            status,
                            std::nullopt});
                    case privacy::PrivacyError::InsecureDowngradeBlocked:
                        return make_err(NetError{
                            NetErrorKind::InsecureDowngradeBlocked,
                            "Blocked TLS downgrade redirect from gemini:// under Tor",
                            status,
                            std::nullopt});
                    default:
                        return make_err(NetError{
                            NetErrorKind::InvalidUri,
                            "Blocked disallowed Gemini redirect scheme",
                            status,
                            std::nullopt});
                }
            }
            if (next_uri.scheme != Scheme::Gemini) {
                return make_err(NetError{
                    NetErrorKind::InvalidUri,
                    "Cross-scheme redirect from gemini:// to " + std::string(scheme_name(next_uri.scheme)) + ":// requires manual navigation",
                    status,
                    std::nullopt});
            }
            current_uri = next_uri;
            continue;
        }

        // Status 40-59: Temporary / Permanent Failure
        if (status >= 40 && status <= 59) {
            return make_err(NetError{
                NetErrorKind::HttpError,
                "Gemini error " + std::to_string(status) + (meta.empty() ? "" : (": " + meta)),
                status,
                std::nullopt});
        }

        // Status 60-69: Client Certificate Required
        if (status >= 60 && status <= 69) {
            return make_err(NetError{
                NetErrorKind::GeminiClientCertRequired,
                "Gemini client certificate required (" + std::to_string(status) + "): " + meta,
                status,
                std::nullopt});
        }

        return make_err(NetError{
            NetErrorKind::GeminiProtocolError,
            "Unsupported Gemini status code: " + std::to_string(status),
            status,
            std::nullopt});
    }

    return make_err(NetError{NetErrorKind::HttpError, "Exceeded maximum Gemini redirects", 0, std::nullopt});
}

} // namespace xanadu::net
