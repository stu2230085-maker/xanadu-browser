#include <xanadu/net/fetcher.hpp>
#include <xanadu/net/uri.hpp>

#include <iostream>

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: xanadu-cli <uri>\n";
        return 1;
    }

    xanadu::net::CurlGlobalGuard curl_guard;

    auto parsed = xanadu::net::parse_uri(argv[1]);
    if (parsed.is_err()) {
        std::cerr << "Invalid URI: " << argv[1] << "\n";
        return 2;
    }

    xanadu::net::Fetcher fetcher;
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
              << "UTF-8 OK:  " << (resp.is_valid_utf8 ? "true" : "false") << "\n";
    return 0;
}
