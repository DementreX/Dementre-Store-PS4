/* Compile/link diagnostic. Running on real hardware is a separate gate. */
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <curl/curl.h>
#include <stdio.h>
#include <string.h>
int main(void) {
 unsigned char random[32], sig[64]; size_t len=sizeof(sig);
 const unsigned char message[]="Dementre diagnostic";
 if(RAND_bytes(random,sizeof(random))!=1) return 1;
 EVP_PKEY *key=EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519,NULL,random,sizeof(random));
 EVP_MD_CTX *ctx=EVP_MD_CTX_new();
 int ok=key&&ctx&&EVP_DigestSignInit(ctx,NULL,NULL,NULL,key)==1&&
  EVP_DigestSign(ctx,sig,&len,message,sizeof(message)-1)==1&&len==64;
 EVP_MD_CTX_free(ctx);ctx=EVP_MD_CTX_new();
 ok=ok&&ctx&&EVP_DigestVerifyInit(ctx,NULL,NULL,NULL,key)==1&&
  EVP_DigestVerify(ctx,sig,len,message,sizeof(message)-1)==1;
 EVP_MD_CTX_free(ctx);EVP_PKEY_free(key);
 if(!ok) return 2;
 SSL_CTX *tls=SSL_CTX_new(TLS_client_method());
 if(!tls) return 3;
 SSL_CTX_free(tls);
 if(curl_global_init(CURL_GLOBAL_DEFAULT)!=CURLE_OK) return 4;
 CURL *curl=curl_easy_init();
 if(!curl){curl_global_cleanup();return 5;}
 const curl_version_info_data *v=curl_version_info(CURLVERSION_NOW);
 ok=v&&(v->features&CURL_VERSION_SSL)&&v->ssl_version&&strstr(v->ssl_version,"OpenSSL")!=NULL;
 ok=ok&&curl_easy_setopt(curl,CURLOPT_SSL_VERIFYPEER,1L)==CURLE_OK&&
  curl_easy_setopt(curl,CURLOPT_SSL_VERIFYHOST,2L)==CURLE_OK&&
  curl_easy_setopt(curl,CURLOPT_PROTOCOLS_STR,"https")==CURLE_OK;
 curl_easy_cleanup(curl);curl_global_cleanup();
 puts(ok?"Crypto/TLS diagnostic OK (no network request)":"Crypto/TLS diagnostic failed");
 return ok?0:6;
}
