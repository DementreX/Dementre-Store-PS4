#pragma once
#include <curl/curl.h>
#include <openssl/ssl.h>
#include <stdexcept>
#include <cstdio>

namespace dementre {
inline void initialize_network() {
    static const bool ready = [] {
        std::fputs("network: OpenSSL init\n", stderr);
        std::fflush(stderr);
        if (OPENSSL_init_ssl(0, nullptr) != 1)
            throw std::runtime_error("OpenSSL initialization failed");
        std::fputs("network: curl global init\n", stderr);
        std::fflush(stderr);
        const auto rc = curl_global_init(CURL_GLOBAL_DEFAULT);
        if (rc != CURLE_OK)
            throw std::runtime_error(curl_easy_strerror(rc));
        std::fputs("network: initialized\n", stderr);
        std::fflush(stderr);
        return true;
    }();
    (void)ready;
    // Process-lifetime initialization: never tear down curl between workers.
}
}
