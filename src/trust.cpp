#include "trust.hpp"
#include <array>
#include <cstdlib>
#include <memory>
#include <openssl/evp.h>
#include <openssl/pem.h>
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

size_t checkCertificates(const std::string& bytes,const Checkpoint& step){
    // No SSL_CTX or file BIO is needed to test parsing and the trust store.
    if(bytes.empty()||bytes.size()>maxBundle)throw std::runtime_error("Размер CA вне границ");
    if(step)step("ca_parse");
    std::unique_ptr<BIO,decltype(&BIO_free)> bio(BIO_new_mem_buf(bytes.data(),int(bytes.size())),BIO_free);
    auto freeList=[](STACK_OF(X509_INFO)* list){sk_X509_INFO_pop_free(list,X509_INFO_free);};
    auto noPassword=[](char*,int,int,void*)->int{return 0;};
    std::unique_ptr<STACK_OF(X509_INFO),decltype(freeList)> list(
        bio?PEM_X509_INFO_read_bio(bio.get(),nullptr,noPassword,nullptr):nullptr,freeList);
    const int count=list?sk_X509_INFO_num(list.get()):0;
    if(count<=0)throw std::runtime_error("Ошибка разбора сертификатов CA");
    if(step)step("ca_store");
    std::unique_ptr<X509_STORE,decltype(&X509_STORE_free)> store(X509_STORE_new(),X509_STORE_free);
    for(int i=0;i<count;++i){
        auto* entry=sk_X509_INFO_value(list.get(),i);
        if(!store||!entry||!entry->x509||entry->x_pkey||entry->crl||!X509_STORE_add_cert(store.get(),entry->x509))
            throw std::runtime_error("Сертификат CA не загружен");
    }
    if(step)step("ca_free");
    return size_t(count);
}

void configure(CURL* handle){
    auto set=[&](CURLoption key,auto value){
        auto code=curl_easy_setopt(handle,key,value);
        if(code!=CURLE_OK)throw std::runtime_error(curl_easy_strerror(code));
    };
    set(CURLOPT_SSL_VERIFYPEER,1L);
    set(CURLOPT_SSL_VERIFYHOST,2L);
#ifdef DEMENTRE_ORBIS
    auto data=readBundle(bundle);
#else
    auto path=std::getenv("DEMENTRE_CA_BUNDLE");
    if(!path)return;
    auto data=storage::read(path,maxBundle);
#endif
    if(data.empty())throw std::runtime_error("Пустой набор CA");
    curl_blob blob{data.data(),data.size(),CURL_BLOB_COPY};
    set(CURLOPT_CAINFO_BLOB,&blob);
}
}
