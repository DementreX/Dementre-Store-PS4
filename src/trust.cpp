#include "trust.hpp"
#include <array>
#include <cstdlib>
#include <memory>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <string_view>
#include <openssl/x509_vfy.h>

namespace dementre::platform::tls {
std::string readBundle(const fs::path& path,const Checkpoint& step){
    if(step)step("ca_read");
    auto data=storage::read(path,maxBundle);
    if(step)step("ca_digest");
    // Match the exact Mozilla bundle checked at packaging. Never trust a file in /data.
    constexpr char expected[]="b6e66569cc3d438dd5abe514d0df50005d570bfc96c14dca8f768d020cb96171";
    std::array<unsigned char,EVP_MAX_MD_SIZE> digest{};
    unsigned size=0;
    if(!EVP_Digest(data.data(),data.size(),digest.data(),&size,EVP_sha256(),nullptr)||size!=32)
        throw std::runtime_error("Не удалось вычислить SHA-256 набора CA");
    constexpr char hex[]="0123456789abcdef";
    for(unsigned i=0;i<size;++i)
        if(expected[i*2]!=hex[digest[i]>>4]||expected[i*2+1]!=hex[digest[i]&15])
            throw std::runtime_error("Изменён набор сертификатов CA");
    return data;
}

namespace {
// Alpha 4 stopped in the bulk PEM reader. Give OpenSSL one bounded PEM at a
// time. No combined X509_INFO list, password prompts or file lookups.
size_t populate(X509_STORE* store,std::string_view bytes){
    if(!store||bytes.empty()||bytes.size()>maxBundle)throw std::runtime_error("Размер CA вне границ");
    constexpr std::string_view begin="-----BEGIN CERTIFICATE-----";
    constexpr std::string_view end="-----END CERTIFICATE-----";
    auto noPassword=[](char*,int,int,void*)->int{return 0;};
    size_t count=0;
    for(;;){
        auto start=bytes.find("-----BEGIN ");
        if(start==bytes.npos)break;
        bytes.remove_prefix(start);
        auto last=bytes.find(end);
        if(bytes.substr(0,begin.size())!=begin||last==bytes.npos||last>16384||
           bytes.find("-----BEGIN ",begin.size())<last||count>=256)
            throw std::runtime_error("Ошибка структуры CA");
        auto n=last+end.size();
        if(n<bytes.size()&&bytes[n]=='\r')++n;
        if(n<bytes.size()&&bytes[n]=='\n')++n;
        std::unique_ptr<BIO,decltype(&BIO_free)> bio(BIO_new_mem_buf(bytes.data(),int(n)),BIO_free);
        std::unique_ptr<X509,decltype(&X509_free)> cert(
            bio?PEM_read_bio_X509(bio.get(),nullptr,noPassword,nullptr):nullptr,X509_free);
        if(!cert||X509_STORE_add_cert(store,cert.get())!=1)
            throw std::runtime_error("Сертификат CA не загружен");
        bytes.remove_prefix(n);
        ++count;
    }
    if(!count)throw std::runtime_error("Нет сертификатов CA");
    return count;
}

CURLcode installRoots(CURL*,void* ctx,void*) noexcept {
    try{
        if(!ctx)return CURLE_SSL_CACERT_BADFILE;
#ifdef DEMENTRE_ORBIS
        auto bytes=readBundle(bundle);
#else
        auto path=std::getenv("DEMENTRE_CA_BUNDLE");
        if(!path)return CURLE_SSL_CACERT_BADFILE;
        auto bytes=storage::read(path,maxBundle);
#endif
        auto* ssl=static_cast<SSL_CTX*>(ctx);
        if(!(SSL_CTX_get_verify_mode(ssl)&SSL_VERIFY_PEER))return CURLE_SSL_CACERT_BADFILE;
        // A fresh store excludes ambient system roots and partly loaded bundles.
        std::unique_ptr<X509_STORE,decltype(&X509_STORE_free)> store(X509_STORE_new(),X509_STORE_free);
        auto count=populate(store.get(),bytes);
#ifdef DEMENTRE_ORBIS
        if(count!=rootCount)return CURLE_SSL_CACERT_BADFILE;
#else
        (void)count;
#endif
        if(X509_STORE_set_flags(store.get(),X509_V_FLAG_TRUSTED_FIRST)!=1)
            return CURLE_SSL_CACERT_BADFILE;
        SSL_CTX_set_cert_store(ssl,store.release());
        return CURLE_OK;
    }catch(...){return CURLE_SSL_CACERT_BADFILE;}
}
}

#ifndef DEMENTRE_ORBIS
size_t checkCertificates(const std::string& bytes){
    std::unique_ptr<X509_STORE,decltype(&X509_STORE_free)> store(X509_STORE_new(),X509_STORE_free);
    return populate(store.get(),bytes);
}
#endif

void configure(CURL* handle){
    auto set=[&](CURLoption key,auto value){
        auto code=curl_easy_setopt(handle,key,value);
        if(code!=CURLE_OK)throw std::runtime_error(curl_easy_strerror(code));
    };
    set(CURLOPT_SSL_VERIFYPEER,1L);
    set(CURLOPT_SSL_VERIFYHOST,2L);
#ifndef DEMENTRE_ORBIS
    if(!std::getenv("DEMENTRE_CA_BUNDLE"))return;
#endif
    // libcurl's native CAINFO_BLOB path also calls PEM_X509_INFO_read_bio.
    // Configure the OpenSSL context before the handshake instead.
    auto* version=curl_version_info(CURLVERSION_NOW);
    if(!version||!version->ssl_version||std::string_view(version->ssl_version).substr(0,8)!="OpenSSL/")
        throw std::runtime_error("Требуется резервный транспорт OpenSSL");
    set(CURLOPT_CAINFO,static_cast<const char*>(nullptr));
    set(CURLOPT_CAPATH,static_cast<const char*>(nullptr));
    set(CURLOPT_SSL_CTX_FUNCTION,static_cast<curl_ssl_ctx_callback>(installRoots));
}
}
