#include "update_proof.hpp"
#include "sigstore_trust.hpp"
#include <json-c/json.h>
#include <openssl/evp.h>
#include <openssl/ts.h>
#include <openssl/x509v3.h>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace dementre::proof {
namespace {
using S=std::string;
using View=std::string_view;
template<class T,class F> auto own(T* p,F free){return std::unique_ptr<T,F>(p,free);}
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
const unsigned char* octets(View s){return reinterpret_cast<const unsigned char*>(s.data());}
View value(const ASN1_STRING* s){
    require(s&&ASN1_STRING_length(s)>0,"Пустое поле сертификата");
    return {reinterpret_cast<const char*>(ASN1_STRING_get0_data(s)),size_t(ASN1_STRING_length(s))};
}
S decode(View text,size_t max){
    require(text.size()>=4&&text.size()%4==0&&text.size()<=4*((max+2)/3),"Размер Base64 подписи");
    S bytes(3*(text.size()/4),'\0');
    int n=EVP_DecodeBlock(reinterpret_cast<unsigned char*>(bytes.data()),octets(text),int(text.size()));
    require(n==int(bytes.size()),"Ошибка Base64 подписи");
    bytes.resize(n-(text.back()=='=')-(text[text.size()-2]=='='));
    require(bytes.size()<=max,"Слишком длинное поле подписи");
    return bytes;
}
auto certificate(const S& der){
    auto p=octets(der);
    auto cert=own(d2i_X509(nullptr,&p,long(der.size())),X509_free);
    require(cert&&p==octets(der)+der.size(),"Ошибка сертификата обновления");
    return cert;
}
auto trust(X509* anchor,time_t signingTime){
    auto store=own(X509_STORE_new(),X509_STORE_free);
    require(store&&X509_STORE_add_cert(store.get(),anchor)==1&&
            X509_STORE_set_flags(store.get(),X509_V_FLAG_PARTIAL_CHAIN)==1,"Ошибка доверенного сертификата");
    X509_VERIFY_PARAM_set_time(X509_STORE_get0_param(store.get()),signingTime);
    return store;
}
S digest(View s){
    unsigned char hash[EVP_MAX_MD_SIZE];unsigned len=0;
    require(EVP_Digest(s.data(),s.size(),hash,&len,EVP_sha256(),nullptr)==1&&len==32,"Ошибка SHA-256 подписи");
    return {reinterpret_cast<const char*>(hash),len};
}

// Fulcio certificates live for minutes. Authenticate the RFC 3161 time of
// the exact ECDSA signature before using that time for chain validation.
time_t timestamp(const S& der,const S& signature){
    const auto error="Недействительная метка времени Sigstore";
    auto p=octets(der);
    auto response=own(d2i_TS_RESP(nullptr,&p,long(der.size())),TS_RESP_free);
    require(response&&p==octets(der)+der.size()&&TS_RESP_get_status_info(response.get()),error);
    const auto status=TS_STATUS_INFO_get0_status(TS_RESP_get_status_info(response.get()));
    auto token=TS_RESP_get_token(response.get());
    auto info=TS_RESP_get_tst_info(response.get());
    require(status&&ASN1_INTEGER_get(status)==TS_STATUS_GRANTED&&token&&info&&TS_TST_INFO_get_version(info)==1,error);
    auto imprint=TS_TST_INFO_get_msg_imprint(info);
    require(imprint&&TS_MSG_IMPRINT_get_algo(imprint)&&
            OBJ_obj2nid(TS_MSG_IMPRINT_get_algo(imprint)->algorithm)==NID_sha256&&
            value(TS_MSG_IMPRINT_get_msg(imprint))==digest(signature),error);
    auto epoch=own(ASN1_TIME_set(nullptr,0),ASN1_TIME_free);
    int days=0,seconds=0;
    auto time=TS_TST_INFO_get_time(info);
    require(epoch&&time&&ASN1_TIME_diff(&days,&seconds,epoch.get(),time)==1&&days>0,error);
    const time_t when=time_t(days)*86400+seconds;
    auto root=certificate(decode(pins::tsaRoot,1024));
    auto leaf=certificate(decode(pins::tsaSigner,1024));
    auto store=trust(root.get(),when);
    auto chain=own(sk_X509_new_null(),[](STACK_OF(X509)* s){sk_X509_free(s);});
    require(chain&&sk_X509_push(chain.get(),leaf.get())==1,error);
    X509* signer=nullptr;
    auto ok=TS_RESP_verify_signature(token,chain.get(),store.get(),&signer);
    auto verified=own(signer,X509_free);
    require(ok==1&&verified&&X509_cmp(verified.get(),leaf.get())==0,error);
    return when;
}

void claim(X509* cert,int number,View expected){
    const auto error="Неверный источник подписи GitHub";
    const auto id="1.3.6.1.4.1.57264.1."+std::to_string(number);
    auto oid=own(OBJ_txt2obj(id.c_str(),1),ASN1_OBJECT_free);
    require(bool(oid),error);
    const int i=X509_get_ext_by_OBJ(cert,oid.get(),-1);
    require(i>=0&&X509_get_ext_by_OBJ(cert,oid.get(),i)==-1,error);
    const auto bytes=value(X509_EXTENSION_get_data(X509_get_ext(cert,i)));
    auto p=octets(bytes);
    auto text=own(d2i_ASN1_UTF8STRING(nullptr,&p,long(bytes.size())),ASN1_UTF8STRING_free);
    require(text&&p==octets(bytes)+bytes.size()&&value(text.get())==expected,error);
}
void identity(X509* leaf,time_t when,const S& tag){
    auto issuer=certificate(decode(pins::fulcio,1024));
    auto store=trust(issuer.get(),when);
    auto ctx=own(X509_STORE_CTX_new(),X509_STORE_CTX_free);
    require(ctx&&X509_STORE_CTX_init(ctx.get(),store.get(),leaf,nullptr)==1&&
            X509_verify_cert(ctx.get())==1&&X509_check_ca(leaf)==0&&
            X509_get_key_usage(leaf)==KU_DIGITAL_SIGNATURE&&X509_get_extended_key_usage(leaf)==XKU_CODE_SIGN,
            "Не подтверждён сертификат выпуска");
    const S repo="https://github.com/" DEMENTRE_UPDATE_REPO;
    const S ref="refs/tags/"+tag;
    const S workflow=repo+"/.github/workflows/orbis-probe.yml@"+ref;
    auto names=own(static_cast<GENERAL_NAMES*>(X509_get_ext_d2i(leaf,NID_subject_alt_name,nullptr,nullptr)),GENERAL_NAMES_free);
    const auto name=names&&sk_GENERAL_NAME_num(names.get())==1?sk_GENERAL_NAME_value(names.get(),0):nullptr;
    require(name&&name->type==GEN_URI&&value(name->d.uniformResourceIdentifier)==workflow,
            "Подпись не соответствует тегу выпуска");
    claim(leaf,8,"https://token.actions.githubusercontent.com");
    claim(leaf,9,workflow);
    claim(leaf,11,"github-hosted");
    claim(leaf,12,repo);
    claim(leaf,14,ref);
    claim(leaf,15,"1501072233");
    claim(leaf,17,"325614126");
    claim(leaf,18,workflow);
    claim(leaf,20,"push");
}
void check(EVP_PKEY* key,int type,const EVP_MD* md,View payload,View signature){
    auto ctx=own(EVP_MD_CTX_new(),EVP_MD_CTX_free);
    require(key&&EVP_PKEY_base_id(key)==type&&ctx&&
        EVP_DigestVerifyInit(ctx.get(),nullptr,md,nullptr,key)==1&&
        EVP_DigestVerify(ctx.get(),octets(signature),signature.size(),octets(payload),payload.size())==1,
        "Ошибка подписи обновления");
}
json_object* field(json_object* j,const char* key,json_type type=json_type_object){
    json_object* p=nullptr;
    require(j&&json_object_object_get_ex(j,key,&p)&&p&&json_object_get_type(p)==type,"Недостаточно данных подписи");
    return p;
}
View text(json_object* j,const char* key){
    auto p=field(j,key,json_type_string);
    return {json_object_get_string(p),size_t(json_object_get_string_len(p))};
}
}
void verify(const S& tag,const S& manifest,const S& envelope){
    constexpr size_t prefix=64+44; // Ed25519 signature, then DER SubjectPublicKeyInfo
    require(envelope.size()>prefix&&envelope.size()<=limit,"Размер подписи обновления");
    auto parser=own(json_tokener_new_ex(20),json_tokener_free);
    require(bool(parser),"Недостаточно памяти для подписи");
    json_tokener_set_flags(parser.get(),JSON_TOKENER_STRICT|JSON_TOKENER_VALIDATE_UTF8);
    const auto n=envelope.size()-prefix;
    auto bundle=own(json_tokener_parse_ex(parser.get(),envelope.data()+prefix,int(n)),json_object_put);
    require(bundle&&json_tokener_get_error(parser.get())==json_tokener_success&&
            json_tokener_get_parse_end(parser.get())==n&&json_object_get_type(bundle.get())==json_type_object&&
            text(bundle.get(),"mediaType")=="application/vnd.dev.sigstore.bundle.v0.3+json","Формат подписи Sigstore");
    auto message=field(bundle.get(),"messageSignature");
    auto hash=field(message,"messageDigest");
    const S subject=envelope.substr(0,prefix)+manifest;
    require(text(hash,"algorithm")=="SHA2_256"&&decode(text(hash,"digest"),32)==digest(subject),
            "Нарушена целостность манифеста");
    auto evidence=field(bundle.get(),"verificationMaterial");
    auto stamps=field(field(evidence,"timestampVerificationData"),"rfc3161Timestamps",json_type_array);
    require(json_object_array_length(stamps)==1,"Нет метки времени выпуска");
    auto stamp=json_object_array_get_idx(stamps,0);
    require(stamp&&json_object_get_type(stamp)==json_type_object,"Формат метки времени");
    const S sig=decode(text(message,"signature"),128);
    auto when=timestamp(decode(text(stamp,"signedTimestamp"),4096),sig);
    auto leaf=certificate(decode(text(field(evidence,"certificate"),"rawBytes"),8192));
    identity(leaf.get(),when,tag);
    check(X509_get0_pubkey(leaf.get()),EVP_PKEY_EC,EVP_sha256(),subject,sig);
    auto p=octets(envelope)+64;
    auto pub=own(d2i_PUBKEY(nullptr,&p,44),EVP_PKEY_free);
    require(p==octets(envelope)+prefix,"Формат ключа выпуска");
    check(pub.get(),EVP_PKEY_ED25519,nullptr,manifest,View(envelope.data(),64));
}
}
