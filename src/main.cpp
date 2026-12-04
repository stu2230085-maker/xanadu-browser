#include "net/fetcher.hpp"
#include "ui/app.hpp"

int main(int, char**) {
    xanadu::net::CurlGlobalGuard curl_guard;
    xanadu::ui::XanaduApp app("xanadu_links.sqlite3");
    return app.run();
}
