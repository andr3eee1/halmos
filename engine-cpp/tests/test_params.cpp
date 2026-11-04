#include "check.h"
#include "json.h"
#include "params.h"
#include "sha256.h"

using namespace hm;

static std::string expand(const char*schema,const std::string&seed){
  JVal s;
  std::string err,out;
  if(!json_parse(schema,s,err))return "json:"+err;
  if(!params_expand(s,seed,out,err))return "err:"+err;
  return out;
}

void test_params(){
  CHECK(!is_prime_u64(0));
  CHECK(!is_prime_u64(1));
  CHECK(is_prime_u64(2));
  CHECK(is_prime_u64(1000000007));
  CHECK(is_prime_u64(1000000009));
  CHECK(!is_prime_u64(561));                    // Carmichael
  CHECK(!is_prime_u64(3215031751ULL));          // strong pseudoprime to bases 2, 3, 5, 7
  CHECK(!is_prime_u64(3825123056546413051ULL)); // strong pseudoprime to bases 2..23
  CHECK(is_prime_u64(18446744073709551557ULL)); // largest prime below 2^64
  CHECK(!is_prime_u64(18446744073709551555ULL));
  CHECK_EQ(gcd_u64(84,36),(uint64_t)12);

  // Golden vectors from an independent Python implementation of the spec in params.h.
  std::string seed=seed_derive("test-key",42,7,1);
  CHECK_EQ(hex_encode((const uint8_t*)seed.data(),32),std::string("93ef831f92a81821a21e496fd1717b714e3c6743150b7fe8d591fa1e3de6eb34"));
  const char*schema=
    "{\"a\":{\"type\":\"int\",\"min\":2,\"max\":50},"
    "\"p\":{\"type\":\"prime\",\"min\":1000,\"max\":100000},"
    "\"c\":{\"type\":\"int\",\"min\":1,\"max\":100,\"coprime_with\":\"p\"}}";
  CHECK_EQ(expand(schema,seed),std::string("{\"a\":49,\"c\":63,\"p\":34673}"));
  // Key order in the schema does not matter.
  const char*reordered=
    "{\"c\":{\"coprime_with\":\"p\",\"max\":100,\"min\":1,\"type\":\"int\"},"
    "\"p\":{\"type\":\"prime\",\"min\":1000,\"max\":100000},"
    "\"a\":{\"type\":\"int\",\"min\":2,\"max\":50}}";
  CHECK_EQ(expand(reordered,seed),std::string("{\"a\":49,\"c\":63,\"p\":34673}"));

  std::string s2;
  for(int i=0;i<32;i++)s2+=(char)i;
  CHECK_EQ(expand("{\"z\":{\"type\":\"int\",\"min\":-1000000000000000000,\"max\":1000000000000000000}}",s2),
           std::string("{\"z\":513504634859855074}"));
  CHECK_EQ(expand("{\"big\":{\"type\":\"prime\",\"min\":100000000000000000,\"max\":1000000000000000000}}",s2),
           std::string("{\"big\":973674465453422563}"));

  // Range and determinism over many seeds.
  bool ok=true;
  for(int u=1;u<=200&&ok;u++){
    std::string sd=seed_derive("k",u,1,1),out;
    std::string a=expand("{\"x\":{\"type\":\"int\",\"min\":-3,\"max\":3},\"q\":{\"type\":\"prime\",\"min\":2,\"max\":30}}",sd);
    JVal v;
    std::string err;
    int64_t x,q;
    ok=json_parse(a,v,err)&&json_int(*json_get(v,"x"),x)&&json_int(*json_get(v,"q"),q)&&x>=-3&&x<=3&&q>=2&&q<=30&&is_prime_u64((uint64_t)q);
    ok=ok&&a==expand("{\"x\":{\"type\":\"int\",\"min\":-3,\"max\":3},\"q\":{\"type\":\"prime\",\"min\":2,\"max\":30}}",sd);
  }
  CHECK(ok);
  CHECK_EQ(expand("{\"k\":{\"type\":\"int\",\"min\":5,\"max\":5}}",seed),std::string("{\"k\":5}"));
  CHECK_EQ(expand("{}",seed),std::string("{}"));

  CHECK(expand("{\"p\":{\"type\":\"prime\",\"min\":24,\"max\":28}}",seed).rfind("err:",0)==0);
  CHECK(expand("{\"a\":{\"type\":\"float\",\"min\":1,\"max\":2}}",seed).rfind("err:",0)==0);
  CHECK(expand("{\"a\":{\"type\":\"int\",\"min\":3,\"max\":2}}",seed).rfind("err:",0)==0);
  CHECK(expand("{\"a\":{\"type\":\"int\",\"min\":1,\"max\":2000000000000000000}}",seed).rfind("err:",0)==0);
  CHECK(expand("{\"a\":{\"type\":\"int\",\"min\":1,\"max\":9,\"coprime_with\":\"zz\"}}",seed).rfind("err:",0)==0);
  CHECK(expand("{\"a\":{\"type\":\"int\",\"min\":1,\"max\":9,\"coprime_with\":\"b\"},\"b\":{\"type\":\"int\",\"min\":1,\"max\":9,\"coprime_with\":\"a\"}}",seed).rfind("err:",0)==0);
  CHECK(expand("{\"a\":{\"type\":\"int\",\"min\":1,\"max\":9}}","short").rfind("err:",0)==0);
}
