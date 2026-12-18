#pragma once
#include <openssl/evp.h>
inline int mbedtls_base64_encode(unsigned char* dst,size_t cap,size_t* n,const unsigned char* src,size_t len){if(cap<4*((len+2)/3)+1)return -1;*n=EVP_EncodeBlock(dst,src,len);return 0;}
