#include <xanadu/net/fetcher.hpp>
#include <xanadu/net/gemini_transport.hpp>

#include <curl/curl.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <fstream>
#include <mutex>

namespace xanadu::net {

namespace {

std::mutex g_curl_init_mutex;
int g_curl_init_refcount = 0;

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

void parse_content_type(std::string_view content_type, std::string& mime_out, std::string& charset_out) {
    mime_out.clear();
    charset_out.clear();
    if (content_type.empty()) {
        return;
    }

    const std::size_t semi = content_type.find(';');
    mime_out = to_lower_ascii(trim_ascii(content_type.substr(0, semi)));

    if (semi == std::string_view::npos) {
        return;
    }

    std::string_view params = content_type.substr(semi + 1);
    while (!params.empty()) {
        const std::size_t next = params.find(';');
        std::string_view part = trim_ascii(params.substr(0, next));
        if (const std::size_t eq = part.find('='); eq != std::string_view::npos) {
            const std::string key = to_lower_ascii(trim_ascii(part.substr(0, eq)));
            if (key == "charset") {
                std::string_view val = trim_ascii(part.substr(eq + 1));
                if (val.size() >= 2 && ((val.front() == '"' && val.back() == '"') ||
                                        (val.front() == '\'' && val.back() == '\''))) {
                    val = val.substr(1, val.size() - 2);
                }
                charset_out = std::string(val);
            }
        }
        if (next == std::string_view::npos) {
            break;
        }
        params = params.substr(next + 1);
    }
}

std::string infer_mime_from_extension(const std::filesystem::path& p) {
    const std::string ext = to_lower_ascii(p.extension().string());
    if (ext == ".html" || ext == ".htm" || ext == ".xhtml") return "text/html";
    if (ext == ".gophermap" || ext == ".gopher") return "text/gopher-menu";
    if (ext == ".txt" || ext == ".md" || ext == ".log" || ext == ".csv") return "text/plain";
    if (ext == ".json") return "application/json";
    if (ext == ".xml") return "application/xml";
    if (ext == ".css") return "text/css";
    if (ext == ".js") return "text/javascript";
    return "application/octet-stream";
}

bool is_disallowed_binary_mime(std::string_view mime) noexcept {
    if (mime.empty()) return false;
    if (mime.starts_with("image/") || mime.starts_with("audio/") ||
        mime.starts_with("video/") || mime.starts_with("font/")) {
        return true;
    }
    return mime == "application/pdf" ||
           mime == "application/zip" ||
           mime == "application/gzip" ||
           mime == "application/x-tar" ||
           mime == "application/wasm";
}

struct CurlWriteState {
    std::vector<std::uint8_t>* buffer{nullptr};
    std::size_t max_bytes{0};
    bool reject_binary{true};
    bool size_exceeded{false};
    bool binary_detected{false};
    bool binary_checked{false};
    std::stop_token stop_token;
};

std::size_t curl_write_callback(char* ptr, std::size_t size, std::size_t nmemb, void* userdata) {
    auto* state = static_cast<CurlWriteState*>(userdata);
    const std::size_t chunk_bytes = size * nmemb;
    if (state->stop_token.stop_requested()) {
        return 0; // Abort transfer
    }
    if (state->buffer->size() + chunk_bytes > state->max_bytes) {
        state->size_exceeded = true;
        return 0; // Abort transfer
    }

    const auto* raw = reinterpret_cast<const std::uint8_t*>(ptr);
    state->buffer->insert(state->buffer->end(), raw, raw + chunk_bytes);

    if (state->reject_binary && !state->binary_checked && state->buffer->size() >= 64) {
        state->binary_checked = true;
        if (Fetcher::looks_like_binary(*state->buffer)) {
            state->binary_detected = true;
            return 0;
        }
    }
    return chunk_bytes;
}

int curl_xferinfo_callback(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    const auto* state = static_cast<const CurlWriteState*>(clientp);
    return state->stop_token.stop_requested() ? 1 : 0;
}

bool is_redirect_status(int code) noexcept {
    return code == 301 || code == 302 || code == 303 || code == 307 || code == 308;
}

} // namespace

CurlGlobalGuard::CurlGlobalGuard() {
    std::lock_guard<std::mutex> lock(g_curl_init_mutex);
    if (g_curl_init_refcount == 0) {
        curl_global_init(CURL_GLOBAL_DEFAULT);
    }
    ++g_curl_init_refcount;
}

CurlGlobalGuard::~CurlGlobalGuard() {
    std::lock_guard<std::mutex> lock(g_curl_init_mutex);
    if (g_curl_init_refcount > 0) {
        --g_curl_init_refcount;
        if (g_curl_init_refcount == 0) {
            curl_global_cleanup();
        }
    }
}

struct Fetcher::Impl {
    FetchOptions defaults;
    LocalXanaduLoader xanadu_loader;
    std::shared_ptr<privacy::PrivacyManager> privacy_mgr;
    std::shared_ptr<TofuCertStore> tofu_store;
    CURL* curl_handle{nullptr};
    std::uint64_t last_isolation_epoch{0};

    Impl(
        FetchOptions opts,
        std::shared_ptr<privacy::PrivacyManager> pm,
        std::shared_ptr<TofuCertStore> tofu)
        : defaults(std::move(opts)), privacy_mgr(std::move(pm)), tofu_store(std::move(tofu)) {
        curl_handle = curl_easy_init();
    }

    ~Impl() {
        if (curl_handle != nullptr) {
            curl_easy_cleanup(curl_handle);
        }
    }

    void recreate_curl_handle() {
        if (curl_handle != nullptr) {
            curl_easy_cleanup(curl_handle);
        }
        curl_handle = curl_easy_init();
    }
};

Fetcher::Fetcher(
    FetchOptions defaults,
    std::shared_ptr<privacy::PrivacyManager> privacy_mgr,
    std::shared_ptr<TofuCertStore> tofu_store)
    : impl_(std::make_unique<Impl>(std::move(defaults), std::move(privacy_mgr), std::move(tofu_store))) {}

Fetcher::~Fetcher() = default;
Fetcher::Fetcher(Fetcher&&) noexcept = default;
Fetcher& Fetcher::operator=(Fetcher&&) noexcept = default;

void Fetcher::set_xanadu_loader(LocalXanaduLoader loader) {
    impl_->xanadu_loader = std::move(loader);
}

void Fetcher::set_privacy_manager(std::shared_ptr<privacy::PrivacyManager> privacy_mgr) {
    impl_->privacy_mgr = std::move(privacy_mgr);
}

void Fetcher::set_tofu_store(std::shared_ptr<TofuCertStore> tofu_store) {
    impl_->tofu_store = std::move(tofu_store);
}

bool Fetcher::is_valid_utf8_bytes(const std::vector<std::uint8_t>& bytes) noexcept {
    std::size_t i = 0;
    const std::size_t n = bytes.size();
    while (i < n) {
        const std::uint8_t b0 = bytes[i];
        if (b0 <= 0x7F) {
            ++i;
            continue;
        }
        if ((b0 & 0xE0) == 0xC0) {
            if (i + 1 >= n) return false;
            const std::uint8_t b1 = bytes[i + 1];
            if ((b1 & 0xC0) != 0x80) return false;
            const std::uint32_t cp = (static_cast<std::uint32_t>(b0 & 0x1F) << 6) | (b1 & 0x3F);
            if (cp < 0x80) return false; // Overlong
            i += 2;
        } else if ((b0 & 0xF0) == 0xE0) {
            if (i + 2 >= n) return false;
            const std::uint8_t b1 = bytes[i + 1];
            const std::uint8_t b2 = bytes[i + 2];
            if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80) return false;
            const std::uint32_t cp = (static_cast<std::uint32_t>(b0 & 0x0F) << 12) |
                                     (static_cast<std::uint32_t>(b1 & 0x3F) << 6) |
                                     (b2 & 0x3F);
            if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
            i += 3;
        } else if ((b0 & 0xF8) == 0xF0) {
            if (i + 3 >= n) return false;
            const std::uint8_t b1 = bytes[i + 1];
            const std::uint8_t b2 = bytes[i + 2];
            const std::uint8_t b3 = bytes[i + 3];
            if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80 || (b3 & 0xC0) != 0x80) return false;
            const std::uint32_t cp = (static_cast<std::uint32_t>(b0 & 0x07) << 18) |
                                     (static_cast<std::uint32_t>(b1 & 0x3F) << 12) |
                                     (static_cast<std::uint32_t>(b2 & 0x3F) << 6) |
                                     (b3 & 0x3F);
            if (cp < 0x10000 || cp > 0x10FFFF) return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

bool Fetcher::looks_like_binary(const std::vector<std::uint8_t>& bytes) noexcept {
    if (bytes.empty()) {
        return false;
    }

    // Allow UTF-16 BOMs (handled later by EncodingNormalizer in Layer 3)
    if (bytes.size() >= 2 &&
        ((bytes[0] == 0xFF && bytes[1] == 0xFE) || (bytes[0] == 0xFE && bytes[1] == 0xFF))) {
        return false;
    }

    // Common binary magic headers: PNG, PDF, ZIP, GZIP, ELF, PE
    if (bytes.size() >= 4) {
        if ((bytes[0] == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' && bytes[3] == 'G') ||
            (bytes[0] == '%' && bytes[1] == 'P' && bytes[2] == 'D' && bytes[3] == 'F') ||
            (bytes[0] == 'P' && bytes[1] == 'K' && bytes[2] == 0x03 && bytes[3] == 0x04) ||
            (bytes[0] == 0x7F && bytes[1] == 'E' && bytes[2] == 'L' && bytes[3] == 'F')) {
            return true;
        }
    }

    // Scan up to first 4 KiB for NUL bytes or excessive non-text control characters
    const std::size_t sample_len = std::min<std::size_t>(bytes.size(), 4096);
    std::size_t control_count = 0;
    for (std::size_t i = 0; i < sample_len; ++i) {
        const std::uint8_t b = bytes[i];
        if (b == 0x00) {
            return true;
        }
        if (b < 0x20 && b != '\t' && b != '\n' && b != '\r' && b != 0x1B /* ESC for ISO-2022-JP */) {
            ++control_count;
        }
    }
    return (control_count * 10 > sample_len); // >10% suspicious control bytes
}

Result<FetchResponse, NetError> Fetcher::fetch(
    const ParsedUri& uri,
    std::stop_token stop_token,
    std::optional<FetchOptions> override_opts) {

    const FetchOptions opts = override_opts.value_or(impl_->defaults);
    if (stop_token.stop_requested()) {
        return make_err(NetError{NetErrorKind::Cancelled, "Fetch cancelled before start", 0});
    }

    // 1. Local xanadu:// scheme
    if (uri.scheme == Scheme::Xanadu) {
        if (!impl_->xanadu_loader) {
            return make_err(NetError{NetErrorKind::LocalXanaduNotFound, "No local xanadu:// loader registered", 0});
        }
        return impl_->xanadu_loader(uri);
    }

    // 2. Local file:// scheme (offline-safe fixture loading)
    if (uri.scheme == Scheme::File) {
        const std::string utf8_path = uri.file_path_utf8();
        const std::filesystem::path fs_path(
            std::u8string_view(reinterpret_cast<const char8_t*>(utf8_path.data()), utf8_path.size()));
        std::error_code ec;
        if (!std::filesystem::exists(fs_path, ec) || !std::filesystem::is_regular_file(fs_path, ec)) {
            return make_err(NetError{NetErrorKind::FileNotFound, "File not found: " + utf8_path, 0});
        }

        const auto file_size = std::filesystem::file_size(fs_path, ec);
        if (!ec && file_size > opts.max_body_bytes) {
            return make_err(NetError{NetErrorKind::ResponseTooLarge, "Local file exceeds max_body_bytes", 0});
        }

        std::ifstream ifs(fs_path, std::ios::binary);
        if (!ifs) {
            return make_err(NetError{NetErrorKind::FileNotFound, "Unable to open file: " + uri.file_path_utf8(), 0});
        }

        FetchResponse resp;
        resp.final_uri = uri;
        resp.status_code = 200;
        resp.mime_type = infer_mime_from_extension(fs_path);

        if (!ec && file_size > 0) {
            resp.raw_bytes.resize(static_cast<std::size_t>(file_size));
            ifs.read(reinterpret_cast<char*>(resp.raw_bytes.data()), static_cast<std::streamsize>(file_size));
            resp.raw_bytes.resize(static_cast<std::size_t>(ifs.gcount()));
        }

        if (opts.reject_binary_content && looks_like_binary(resp.raw_bytes)) {
            return make_err(NetError{NetErrorKind::UnsupportedBinaryContent, "Binary file content rejected", 0});
        }
        resp.is_valid_utf8 = is_valid_utf8_bytes(resp.raw_bytes);
        return resp;
    }

    // 2.5. Gemini protocol (TLS + TOFU + Tor socks5h://)
    if (uri.scheme == Scheme::Gemini) {
        GeminiClient gemini(impl_->privacy_mgr, impl_->tofu_store);
        return gemini.fetch(uri, opts, stop_token);
    }

    // 3. Network schemes (https, http, gopher, gophers) via libcurl with manual redirect validation
    if (impl_->curl_handle == nullptr) {
        return make_err(NetError{NetErrorKind::InternalError, "Failed to initialize CURL handle", 0});
    }

    ParsedUri current_uri = uri;
    std::string current_referer = opts.referer;
    const int max_hops = std::max(0, opts.max_redirects);

    for (int hop = 0; hop <= max_hops; ++hop) {
        const std::string_view cur_scheme = scheme_name(current_uri.scheme);

        // Evaluate Tor/privacy routing policy for this hop.
        privacy::RouteDecision decision;
        if (impl_->privacy_mgr) {
            privacy::IsolationContext iso_ctx = opts.isolation;
            if (iso_ctx.first_party_domain.empty()) {
                iso_ctx.first_party_domain = current_uri.host;
            }
            decision = impl_->privacy_mgr->evaluate_request(cur_scheme, current_uri.host, iso_ctx);
        } else if (privacy::is_onion_host(current_uri.host)) {
            // Hard Fail-Closed invariant: NEVER let a .onion hostname reach clearnet DNS even without PrivacyManager.
            return make_err(NetError{
                NetErrorKind::OnionRequiresTor,
                "Fail-Closed: .onion host requires Tor socks5h:// proxy",
                0});
        }

        if (decision.action == privacy::RouteAction::BlockTracker) {
            return make_err(NetError{NetErrorKind::TrackerBlocked, decision.block_reason, 0});
        }
        if (decision.action == privacy::RouteAction::BlockFailClosed) {
            const NetErrorKind kind = privacy::is_onion_host(current_uri.host)
                ? NetErrorKind::OnionRequiresTor
                : NetErrorKind::TorProxyUnavailable;
            return make_err(NetError{kind, decision.block_reason, 0});
        }

        const bool routed_via_tor = (decision.action == privacy::RouteAction::ProxySocks5h);
        if (routed_via_tor) {
            if (!decision.proxy.has_value()) {
                return make_err(NetError{
                    NetErrorKind::TorProxyUnavailable,
                    "Fail-Closed: Tor proxy endpoint is not configured",
                    0});
            }
            // If NEWNYM bumped the isolation epoch, destroy and recreate CURL* so keep-alive
            // connections on old circuits are torn down immediately.
            if (decision.isolation_epoch != impl_->last_isolation_epoch) {
                impl_->recreate_curl_handle();
                impl_->last_isolation_epoch = decision.isolation_epoch;
                if (impl_->curl_handle == nullptr) {
                    return make_err(NetError{
                        NetErrorKind::InternalError, "Failed to recreate CURL handle after NEWNYM", 0});
                }
            }
        }

        CURL* curl = impl_->curl_handle;
        curl_easy_reset(curl);

        const std::string url_str = current_uri.canonical_str(false);
        FetchResponse resp;
        resp.final_uri = current_uri;
        resp.routed_via_tor = routed_via_tor;
        resp.tor_isolation_epoch = decision.isolation_epoch;

        CurlWriteState write_state;
        write_state.buffer = &resp.raw_bytes;
        write_state.max_bytes = opts.max_body_bytes;
        write_state.reject_binary = opts.reject_binary_content;
        write_state.stop_token = stop_token;

        curl_easy_setopt(curl, CURLOPT_URL, url_str.c_str());
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        // Disable libcurl automatic redirects so every hop is validated by TorPolicyEngine!
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(opts.connect_timeout_ms));
        curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, static_cast<long>(opts.total_timeout_ms));
        curl_easy_setopt(curl, CURLOPT_MAXFILESIZE_LARGE, static_cast<curl_off_t>(opts.max_body_bytes));
        curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");

        struct curl_slist* headers = nullptr;
        if (decision.normalize_headers) {
            const auto hardened = privacy::hardened_headers();
            curl_easy_setopt(curl, CURLOPT_USERAGENT, hardened.user_agent.c_str());
            const std::string accept_lang = "Accept-Language: " + hardened.accept_language;
            headers = curl_slist_append(headers, accept_lang.c_str());
            if (hardened.disable_cookies) {
                curl_easy_setopt(curl, CURLOPT_COOKIEFILE, nullptr);
            }
        } else {
            curl_easy_setopt(curl, CURLOPT_USERAGENT, opts.user_agent.c_str());
        }

        if (decision.strip_referer) {
            headers = curl_slist_append(headers, "Referer:");
        } else if (!current_referer.empty()) {
            curl_easy_setopt(curl, CURLOPT_REFERER, current_referer.c_str());
        }

        if (headers != nullptr) {
            curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        }

        std::string proxy_url;
        if (routed_via_tor) {
            proxy_url = decision.proxy->canonical_url();
            // Enforce remote DNS resolution via SOCKS5_HOSTNAME (ATYP=0x03).
            curl_easy_setopt(curl, CURLOPT_PROXY, proxy_url.c_str());
            curl_easy_setopt(curl, CURLOPT_PROXYTYPE, CURLPROXY_SOCKS5_HOSTNAME);
            curl_easy_setopt(curl, CURLOPT_PROXYUSERNAME, decision.socks_username.c_str());
            curl_easy_setopt(curl, CURLOPT_PROXYPASSWORD, decision.socks_password.c_str());
            curl_easy_setopt(curl, CURLOPT_DNS_CACHE_TIMEOUT, 0L);
        }

#if LIBCURL_VERSION_NUM >= 0x075500
        curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https,http,gopher,gophers");
#else
        curl_easy_setopt(curl, CURLOPT_PROTOCOLS, CURLPROTO_HTTPS | CURLPROTO_HTTP | CURLPROTO_GOPHER | CURLPROTO_GOPHERS);
#endif

        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &curl_write_callback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &write_state);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, &curl_xferinfo_callback);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &write_state);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);

        const CURLcode rc = curl_easy_perform(curl);
        if (headers != nullptr) {
            curl_slist_free_all(headers);
            headers = nullptr;
        }

        if (write_state.stop_token.stop_requested() || rc == CURLE_ABORTED_BY_CALLBACK) {
            return make_err(NetError{NetErrorKind::Cancelled, "Fetch cancelled", static_cast<int>(rc)});
        }
        if (write_state.size_exceeded || rc == CURLE_FILESIZE_EXCEEDED) {
            return make_err(NetError{NetErrorKind::ResponseTooLarge, "Response exceeded max_body_bytes", static_cast<int>(rc)});
        }
        if (write_state.binary_detected) {
            return make_err(NetError{NetErrorKind::UnsupportedBinaryContent, "Binary response content rejected", 0});
        }
        if (rc != CURLE_OK) {
            NetErrorKind kind = NetErrorKind::ConnectionFailed;
            if (routed_via_tor && (rc == CURLE_COULDNT_CONNECT || rc == CURLE_COULDNT_RESOLVE_PROXY ||
                                   rc == CURLE_PROXY || rc == CURLE_RECV_ERROR || rc == CURLE_GOT_NOTHING)) {
                // Fail-Closed: NEVER fall back to clearnet when Tor SOCKS5h proxy is unreachable.
                kind = NetErrorKind::TorProxyUnavailable;
            } else if (rc == CURLE_OPERATION_TIMEDOUT) {
                kind = NetErrorKind::Timeout;
            } else if (rc == CURLE_SSL_CONNECT_ERROR || rc == CURLE_PEER_FAILED_VERIFICATION ||
                       rc == CURLE_SSL_CERTPROBLEM || rc == CURLE_SSL_CACERT_BADFILE) {
                kind = NetErrorKind::TlsError;
            }
            return make_err(NetError{kind, curl_easy_strerror(rc), static_cast<int>(rc)});
        }

        if (current_uri.scheme == Scheme::Https || current_uri.scheme == Scheme::Http) {
            long http_code = 0;
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
            resp.status_code = static_cast<int>(http_code);

            // Handle manual redirects with cross-boundary & downgrade guards
            if (is_redirect_status(resp.status_code)) {
                char* redirect_url = nullptr;
                if (curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &redirect_url) == CURLE_OK &&
                    redirect_url != nullptr && redirect_url[0] != '\0') {
                    if (hop == max_hops) {
                        return make_err(NetError{NetErrorKind::HttpError, "Too many redirects", resp.status_code});
                    }
                    auto next_uri_res = resolve_uri(current_uri, redirect_url);
                    if (next_uri_res.is_err()) {
                        return make_err(NetError{NetErrorKind::InvalidUri, "Invalid redirect target URI", 0});
                    }
                    const ParsedUri& next_uri = next_uri_res.value();
                    const std::string_view next_scheme = scheme_name(next_uri.scheme);

                    Result<std::monostate, privacy::PrivacyError> redir_check{std::monostate{}};
                    if (impl_->privacy_mgr) {
                        redir_check = impl_->privacy_mgr->validate_redirect(
                            cur_scheme, current_uri.host, next_scheme, next_uri.host, routed_via_tor);
                    } else {
                        privacy::TorPolicyEngine default_policy;
                        redir_check = default_policy.validate_redirect(
                            cur_scheme, current_uri.host, next_scheme, next_uri.host, routed_via_tor);
                    }

                    if (redir_check.is_err()) {
                        switch (redir_check.error()) {
                            case privacy::PrivacyError::CrossBoundaryRedirectBlocked:
                                return make_err(NetError{
                                    NetErrorKind::CrossBoundaryRedirectBlocked,
                                    "Blocked cross-boundary clearnet <-> .onion redirect",
                                    resp.status_code});
                            case privacy::PrivacyError::InsecureDowngradeBlocked:
                                return make_err(NetError{
                                    NetErrorKind::InsecureDowngradeBlocked,
                                    "Blocked HTTPS -> HTTP downgrade under Tor",
                                    resp.status_code});
                            default:
                                return make_err(NetError{
                                    NetErrorKind::InvalidUri,
                                    "Blocked disallowed redirect scheme",
                                    resp.status_code});
                        }
                    }

                    // Symmetric with GeminiClient: require explicit user navigation across HTTP(S) -> Gemini boundary.
                    if (next_uri.scheme == Scheme::Gemini) {
                        return make_err(NetError{
                            NetErrorKind::InvalidUri,
                            "Cross-scheme redirect to gemini:// requires manual navigation",
                            resp.status_code});
                    }

                    current_referer = decision.strip_referer ? std::string{} : current_uri.canonical_str(false);
                    current_uri = next_uri;
                    continue;
                }
            }

            char* content_type = nullptr;
            if (curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &content_type) == CURLE_OK && content_type != nullptr) {
                parse_content_type(content_type, resp.mime_type, resp.header_charset);
            } else {
                resp.mime_type = "text/html";
            }

            if (opts.reject_binary_content && is_disallowed_binary_mime(resp.mime_type)) {
                return make_err(NetError{NetErrorKind::UnsupportedBinaryContent, "Disallowed binary MIME: " + resp.mime_type, 0});
            }
        } else if (current_uri.scheme == Scheme::Gopher || current_uri.scheme == Scheme::Gophers) {
            resp.status_code = 200;
            resp.mime_type = (current_uri.gopher_type == GopherItemKind::TextFile)
                ? "text/plain"
                : "text/gopher-menu";
        }

        if (opts.reject_binary_content && looks_like_binary(resp.raw_bytes)) {
            return make_err(NetError{NetErrorKind::UnsupportedBinaryContent, "Binary response body rejected", 0});
        }

        resp.is_valid_utf8 = is_valid_utf8_bytes(resp.raw_bytes);
        return resp;
    }

    return make_err(NetError{NetErrorKind::HttpError, "Exceeded maximum redirects", 0});
}

} // namespace xanadu::net
