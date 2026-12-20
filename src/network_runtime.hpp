#pragma once
#include <curl/curl.h>
#include <openssl/ssl.h>
#include <stdexcept>
#include "platform.hpp"

namespace dementre {
inline void initialize_network() {
    if (platform::systemInfo().networkError) throw std::runtime_error("Сеть Orbis недоступна");
    static const bool ready = [] {
        if (OPENSSL_init_ssl(0, nullptr) != 1)
            throw std::runtime_error("OpenSSL initialization failed");
        const auto rc = curl_global_init(CURL_GLOBAL_DEFAULT);
        if (rc != CURLE_OK)
            throw std::runtime_error(curl_easy_strerror(rc));
        return true;
    }();
    (void)ready;
    // Process-lifetime initialization: never tear down curl between workers.
}
}
