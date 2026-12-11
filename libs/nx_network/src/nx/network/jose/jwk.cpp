// Copyright 2018-present Network Optix, Inc. Licensed under MPL 2.0: www.mozilla.org/MPL/2.0/

#include "jwk.h"

#include <openssl/bio.h>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/param_build.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>

#include <nx/utils/base64.h>
#include <nx/utils/std/cppnx.h>
#include <nx/utils/uuid.h>

namespace nx::network::jwk {

std::string Key::kty() const
{
    return get<std::string>("kty").value_or(std::string());
}

void Key::setKty(const std::string& value)
{
    set("kty", value);
}

Use Key::use() const
{
    return get<Use>("use").value_or(Use::sig);
}

void Key::setUse(const Use& value)
{
    set("use", value);
}

std::vector<KeyOp> Key::keyOps() const
{
    return get<std::vector<KeyOp>>("key_ops").value_or(std::vector<KeyOp>());
}

void Key::setKeyOps(const std::vector<KeyOp>& value)
{
    set("key_ops", value);
}

std::string Key::alg() const
{
    return get<std::string>("alg").value_or(std::string());
}

void Key::setAlg(const std::string& value)
{
    set("alg", value);
}

std::string Key::kid() const
{
    return get<std::string>("kid").value_or(std::string());
}

void Key::setKid(const std::string& value)
{
    set("kid", value);
}

//--------------------------------------------------------------------------------------------------
// RS256 asymmetric key signing and verification.

static std::string bnToBase64Url(const BIGNUM* bn)
{
    int len = BN_num_bytes(bn);
    unsigned char* buffer = new unsigned char[len];

    BN_bn2bin(bn, buffer);
    std::string b64 = nx::utils::toBase64Url(std::string_view((const char*) buffer, len));

    delete[] buffer;
    return b64;
}

static std::string bignumParamToBase64Url(const EVP_PKEY* pkey, const std::string& name)
{
    BIGNUM* bn = nullptr;
    if (!EVP_PKEY_get_bn_param(pkey, name.c_str(), &bn))
        return {};
    const auto bnGuard = nx::wrapUnique(bn, &BN_free);
    return bnToBase64Url(bn);
}

using BignumPtr = std::unique_ptr<BIGNUM, decltype(&BN_free)>;

static BignumPtr base64UrlToBignum(const std::string& value)
{
    const std::string binary = nx::utils::fromBase64Url(value);
    return BignumPtr(
        BN_bin2bn((const unsigned char*) binary.data(), (int) binary.size(), nullptr),
        &BN_free);
}

static EVP_PKEY* jwkToRsa(const Key& jwkKey)
{
    if (!jwkKey.contains("n") || !jwkKey.contains("e"))
        return nullptr;

    const auto n = base64UrlToBignum(*jwkKey.get<std::string>("n"));
    const auto e = base64UrlToBignum(*jwkKey.get<std::string>("e"));
    BignumPtr d(nullptr, &BN_free);
    if (jwkKey.contains("d"))
        d = base64UrlToBignum(*jwkKey.get<std::string>("d"));

    const auto builder = nx::wrapUnique(OSSL_PARAM_BLD_new(), &OSSL_PARAM_BLD_free);
    OSSL_PARAM_BLD_push_BN(builder.get(), OSSL_PKEY_PARAM_RSA_N, n.get());
    OSSL_PARAM_BLD_push_BN(builder.get(), OSSL_PKEY_PARAM_RSA_E, e.get());
    if (d)
        OSSL_PARAM_BLD_push_BN(builder.get(), OSSL_PKEY_PARAM_RSA_D, d.get());
    const auto params = nx::wrapUnique(OSSL_PARAM_BLD_to_param(builder.get()), &OSSL_PARAM_free);

    const auto context =
        nx::wrapUnique(EVP_PKEY_CTX_new_from_name(nullptr, "RSA", nullptr), &EVP_PKEY_CTX_free);
    EVP_PKEY* pkey = nullptr;
    if (EVP_PKEY_fromdata_init(context.get()) <= 0
        || EVP_PKEY_fromdata(
               context.get(),
               &pkey,
               d ? EVP_PKEY_KEYPAIR : EVP_PKEY_PUBLIC_KEY,
               params.get())
            <= 0)
    {
        return nullptr;
    }
    return pkey;
}

static std::expected<KeyPair, std::string /*error*/> generateEd25519KeyPair()
{
    // Ed25519 keygen via OpenSSL. Raw accessors give the 32-byte public
    // and 32-byte private halves directly, which map straight onto the
    // OKP JWK form (RFC 8037).
    EVP_PKEY* pkey = nullptr;
    EVP_PKEY_CTX* pctx = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr);
    if (!pctx)
        return std::unexpected<std::string>("EVP_PKEY_CTX_new_id(ED25519) failed");

    if (EVP_PKEY_keygen_init(pctx) <= 0 || EVP_PKEY_keygen(pctx, &pkey) <= 0)
    {
        EVP_PKEY_CTX_free(pctx);
        return std::unexpected<std::string>("EVP_PKEY_keygen(ED25519) failed");
    }
    EVP_PKEY_CTX_free(pctx);

    unsigned char pub[32];
    size_t pubLen = sizeof(pub);
    unsigned char priv[32];
    size_t privLen = sizeof(priv);
    if (EVP_PKEY_get_raw_public_key(pkey, pub, &pubLen) != 1
        || EVP_PKEY_get_raw_private_key(pkey, priv, &privLen) != 1)
    {
        EVP_PKEY_free(pkey);
        return std::unexpected<std::string>("Failed to extract raw Ed25519 key bytes");
    }
    EVP_PKEY_free(pkey);

    const auto xB64 = nx::utils::toBase64Url(std::string_view((const char*) pub, pubLen));
    const auto dB64 = nx::utils::toBase64Url(std::string_view((const char*) priv, privLen));
    const std::string kid = nx::Uuid::createUuid().toSimpleStdString();

    Key publicKey, privateKey;
    publicKey.setKty("OKP");
    publicKey.setUse(Use::sig);
    publicKey.setAlg("EdDSA");
    publicKey.setKid(kid);
    publicKey.set("crv", std::string("Ed25519"));
    publicKey.set("x", xB64);
    publicKey.setKeyOps({KeyOp::verify});

    privateKey.setKty("OKP");
    privateKey.setUse(Use::sig);
    privateKey.setAlg("EdDSA");
    privateKey.setKid(kid);
    privateKey.set("crv", std::string("Ed25519"));
    privateKey.set("x", xB64);
    privateKey.set("d", dB64);
    privateKey.setKeyOps({KeyOp::sign});

    return KeyPair{.pub = publicKey, .priv = privateKey};
}

std::expected<KeyPair, std::string /*error*/> generateKeyPairForSigning(const Algorithm& algorithm)
{
    if (algorithm == Algorithm::EdDSA)
        return generateEd25519KeyPair();

    // RS256 (default / legacy path).
    // Key size for RSA, typically 2048 or 3072 bits for RS256
    const int keySize = 2048;

    const auto rsa = nx::wrapUnique(EVP_RSA_gen(keySize), &EVP_PKEY_free);
    if (!rsa)
        return std::unexpected<std::string>("EVP_RSA_gen failed");

    // Convert BIGNUMs to Base64URL encoded strings
    std::string n_b64 = bignumParamToBase64Url(rsa.get(), OSSL_PKEY_PARAM_RSA_N);
    std::string e_b64 = bignumParamToBase64Url(rsa.get(), OSSL_PKEY_PARAM_RSA_E);
    std::string d_b64 = bignumParamToBase64Url(rsa.get(), OSSL_PKEY_PARAM_RSA_D);

    const std::string kid = nx::Uuid::createUuid().toSimpleStdString();

    // Populate JWK structures
    Key publicKey, privateKey;
    // Public key components
    publicKey.setKty("RSA");
    publicKey.setUse(Use::sig);
    publicKey.setAlg("RS256");
    publicKey.setKid(kid);
    publicKey.set("n", n_b64);
    publicKey.set("e", e_b64);
    publicKey.setKeyOps({KeyOp::verify});

    // Private key components (includes public components as well)
    privateKey.setKty("RSA");
    privateKey.setUse(Use::sig);
    privateKey.setAlg("RS256");
    privateKey.setKid(kid);
    privateKey.set("n", n_b64);
    privateKey.set("e", e_b64);
    privateKey.set("d", d_b64);
    privateKey.setKeyOps({KeyOp::sign});

    // Return the key pair
    return KeyPair{.pub = publicKey, .priv = privateKey};
}

//-------------------------------------------------------------------------------------------------

struct ParsedKeyImpl
{
    const std::string algorithm;
    const std::string kid;

    EVP_PKEY* key = nullptr;
    const std::string binaryKey;

    ParsedKeyImpl(std::string algorithm, std::string kid, EVP_PKEY* key):
        algorithm(std::move(algorithm)),
        kid(std::move(kid)),
        key(key)
    {
    }

    ParsedKeyImpl(std::string algorithm, std::string kid, std::string binaryKey):
        algorithm(std::move(algorithm)),
        kid(std::move(kid)),
        binaryKey(std::move(binaryKey))
    {
    }

    ~ParsedKeyImpl()
    {
        if (key)
            EVP_PKEY_free(key);
    }

    ParsedKeyImpl(const ParsedKeyImpl&) = delete;
    ParsedKeyImpl(ParsedKeyImpl&&) = delete;
};

ParsedKey::ParsedKey() = default;

ParsedKey::ParsedKey(std::unique_ptr<ParsedKeyImpl> impl):
    m_impl(std::move(impl))
{
}

ParsedKey::ParsedKey(ParsedKey&& rhs)
{
    m_impl = std::exchange(rhs.m_impl, nullptr);
}

ParsedKey::~ParsedKey() = default;

const std::string& ParsedKey::kid() const
{
    return m_impl->kid;
}

const std::string& ParsedKey::algorithm() const
{
    return m_impl->algorithm;
}

ParsedKeyImpl* ParsedKey::impl() const
{
    return m_impl.get();
}

ParsedKey& ParsedKey::operator=(ParsedKey&& rhs)
{
    m_impl = std::exchange(rhs.m_impl, nullptr);
    return *this;
}

static std::expected<EVP_PKEY*, std::string> jwkToEd25519Pkey(const Key& key)
{
    // RFC 8037: OKP/Ed25519 JWK carries the raw 32-byte public key in 'x'
    // and (for a private key) the raw 32-byte secret in 'd'. OpenSSL's
    // EVP_PKEY_new_raw_*_key consumes exactly those bytes.
    if (key.get<std::string>("crv").value_or("") != "Ed25519")
        return std::unexpected<std::string>("EdDSA JWK must have crv=Ed25519");

    const auto d = key.get<std::string>("d");
    if (d)
    {
        const auto priv = nx::utils::fromBase64Url(*d);
        if (priv.size() != 32)
            return std::unexpected<std::string>("Ed25519 private key must be 32 bytes");
        EVP_PKEY* pkey = EVP_PKEY_new_raw_private_key(
            EVP_PKEY_ED25519,
            nullptr,
            reinterpret_cast<const unsigned char*>(priv.data()),
            priv.size());
        if (!pkey)
            return std::unexpected<std::string>("EVP_PKEY_new_raw_private_key failed");
        return pkey;
    }

    const auto x = key.get<std::string>("x");
    if (!x)
        return std::unexpected<std::string>("EdDSA JWK missing both 'd' and 'x'");
    const auto pub = nx::utils::fromBase64Url(*x);
    if (pub.size() != 32)
        return std::unexpected<std::string>("Ed25519 public key must be 32 bytes");
    EVP_PKEY* pkey = EVP_PKEY_new_raw_public_key(
        EVP_PKEY_ED25519,
        nullptr,
        reinterpret_cast<const unsigned char*>(pub.data()),
        pub.size());
    if (!pkey)
        return std::unexpected<std::string>("EVP_PKEY_new_raw_public_key failed");
    return pkey;
}

std::expected<ParsedKey, std::string /*error*/> parseKey(const Key& key)
{
    if (key.alg() == "RS256")
    {
        EVP_PKEY* signing_key = jwkToRsa(key);
        if (!signing_key)
            return std::unexpected<std::string>("Cannot convert JWK to RSA");

        return ParsedKey(std::make_unique<ParsedKeyImpl>(key.alg(), key.kid(), signing_key));
    }
    else if (key.alg() == "EdDSA")
    {
        auto pkey = jwkToEd25519Pkey(key);
        if (!pkey)
            return std::unexpected<std::string>(pkey.error());
        return ParsedKey(std::make_unique<ParsedKeyImpl>(key.alg(), key.kid(), *pkey));
    }
    else if (key.alg() == "HS256")
    {
        const auto k = key.get<std::string>("k");
        if (!k)
            return std::unexpected<std::string>(
                "Inappropriate key for HS256 signing: no 'k' attribute");

        // Decode the key from Base64URL.
        return ParsedKey(
            std::make_unique<ParsedKeyImpl>(key.alg(), key.kid(), nx::utils::fromBase64Url(*k)));
    }

    return std::unexpected<std::string>("alg '" + key.alg() + "' is not supported");
}

//-------------------------------------------------------------------------------------------------

std::expected<SignResult, std::string /*error*/> rs256Sign(
    const std::string_view message,
    const ParsedKey& key);

bool rs256Verify(
    const std::string_view message,
    const std::string_view signature,
    const ParsedKey& key);

std::expected<SignResult, std::string /*error*/> eddsaSign(
    const std::string_view message,
    const ParsedKey& key);

bool eddsaVerify(
    const std::string_view message,
    const std::string_view signature,
    const ParsedKey& key);

std::expected<SignResult, std::string /*error*/> hs256Sign(
    const std::string_view message,
    const ParsedKey& key);

bool hs256Verify(
    const std::string_view message,
    const std::string_view signature,
    const ParsedKey& key);

//-------------------------------------------------------------------------------------------------

std::expected<std::string /*alg*/, std::string /*err*/> getAlgorithmForSigning(const Key& key)
{
    const auto alg = key.alg();
    if (alg.empty())
        return std::unexpected<std::string>("Key must specify alg to use for signing");

    if (alg == "RS256" || alg == "EdDSA" || alg == "HS256")
        return alg;
    else
        return std::unexpected<std::string>("alg '" + alg + "' is not supported for signing");
}

std::expected<SignResult, std::string /*error*/> sign(
    const std::string_view message,
    const ParsedKey& key)
{
    if (key.impl()->algorithm == "RS256")
        return rs256Sign(message, key);
    else if (key.impl()->algorithm == "EdDSA")
        return eddsaSign(message, key);
    else if (key.impl()->algorithm == "HS256")
        return hs256Sign(message, key);
    else
        return std::unexpected<std::string>(
            "alg '" + key.impl()->algorithm + "' is not supported for signing");
}

std::expected<SignResult, std::string /*error*/> sign(
    const std::string_view message,
    const Key& key)
{
    const auto alg = key.alg();
    if (alg.empty())
        return std::unexpected<std::string>("Key must specify alg to use for signing");

    const auto keyOps = key.keyOps();
    if (std::count(keyOps.begin(), keyOps.end(), KeyOp::sign) == 0)
    {
        return std::unexpected<std::string>("Cannot proceed with signing given a key "
                                            "that does not specify 'sign' operation");
    }

    const auto parsedKey = parseKey(key);
    if (!parsedKey)
    {
        return std::unexpected<std::string>(
            "Cannot parse the key for signing: " + parsedKey.error());
    }

    return sign(message, *parsedKey);
}

bool verify(
    const std::string_view message,
    const std::string_view signature,
    const std::string_view algorithm,
    const ParsedKey& key)
{
    std::string alg(algorithm);
    if (!key.impl()->algorithm.empty())
        alg = key.impl()->algorithm;

    if (alg == "RS256")
        return rs256Verify(message, signature, key);
    else if (alg == "EdDSA")
        return eddsaVerify(message, signature, key);
    else if (alg == "HS256")
        return hs256Verify(message, signature, key);
    else
        return false;
}

bool verify(
    const std::string_view message,
    const std::string_view signature,
    const std::string_view algorithm,
    const Key& key)
{
    const auto parsedKey = parseKey(key);
    if (!parsedKey)
        return false;

    return verify(message, signature, algorithm, *parsedKey);
}

//-------------------------------------------------------------------------------------------------
// RS256 asymmetric key signing and verification.

std::expected<SignResult, std::string /*error*/> rs256Sign(
    const std::string_view message,
    const ParsedKey& key)
{
    unsigned char signature[256]; //< Size depends on RSA key size.
    unsigned int sig_len = 0;

    EVP_MD_CTX* md_ctx = EVP_MD_CTX_new();
    EVP_SignInit(md_ctx, EVP_sha256());
    EVP_SignUpdate(md_ctx, message.data(), message.size());
    EVP_SignFinal(md_ctx, signature, &sig_len, key.impl()->key);
    EVP_MD_CTX_free(md_ctx);

    // Convert signature to Base64URL or required format.
    std::string encoded_sig =
        nx::utils::toBase64Url(std::string_view((const char*) signature, sig_len));

    return SignResult{.alg = "RS256", .signature = encoded_sig};
}

bool rs256Verify(
    const std::string_view message,
    const std::string_view signature,
    const ParsedKey& key)
{
    EVP_MD_CTX* md_ctx = EVP_MD_CTX_new();
    EVP_VerifyInit(md_ctx, EVP_sha256());
    EVP_VerifyUpdate(md_ctx, message.data(), message.size());

    std::string decoded_signature = nx::utils::fromBase64Url(signature);
    int verify_status = EVP_VerifyFinal(
        md_ctx,
        (const unsigned char*) decoded_signature.data(),
        decoded_signature.size(),
        key.impl()->key);

    EVP_MD_CTX_free(md_ctx);

    return verify_status == 1;
}

//--------------------------------------------------------------------------------------------------
// EdDSA (Ed25519) asymmetric key signing and verification — RFC 8037.

std::expected<SignResult, std::string /*error*/> eddsaSign(
    const std::string_view message,
    const ParsedKey& key)
{
    // Ed25519 signatures are a fixed 64 bytes. EVP_DigestSignInit is called
    // with a NULL digest because Ed25519 hashes internally — passing a
    // digest like SHA-256 here would break signing.
    EVP_MD_CTX* md_ctx = EVP_MD_CTX_new();
    if (!md_ctx)
        return std::unexpected<std::string>("EVP_MD_CTX_new failed");

    if (EVP_DigestSignInit(md_ctx, nullptr, nullptr, nullptr, key.impl()->key) != 1)
    {
        EVP_MD_CTX_free(md_ctx);
        return std::unexpected<std::string>("EVP_DigestSignInit(EdDSA) failed");
    }

    unsigned char signature[64];
    size_t sig_len = sizeof(signature);
    const int rc = EVP_DigestSign(
        md_ctx,
        signature,
        &sig_len,
        reinterpret_cast<const unsigned char*>(message.data()),
        message.size());
    EVP_MD_CTX_free(md_ctx);
    if (rc != 1 || sig_len != 64)
        return std::unexpected<std::string>("EVP_DigestSign(EdDSA) failed");

    return SignResult{
        .alg = "EdDSA",
        .signature = nx::utils::toBase64Url(
            std::string_view(reinterpret_cast<const char*>(signature), sig_len)),
    };
}

bool eddsaVerify(
    const std::string_view message,
    const std::string_view signature,
    const ParsedKey& key)
{
    EVP_MD_CTX* md_ctx = EVP_MD_CTX_new();
    if (!md_ctx)
        return false;

    if (EVP_DigestVerifyInit(md_ctx, nullptr, nullptr, nullptr, key.impl()->key) != 1)
    {
        EVP_MD_CTX_free(md_ctx);
        return false;
    }

    const std::string decoded = nx::utils::fromBase64Url(signature);
    const int rc = EVP_DigestVerify(
        md_ctx,
        reinterpret_cast<const unsigned char*>(decoded.data()),
        decoded.size(),
        reinterpret_cast<const unsigned char*>(message.data()),
        message.size());
    EVP_MD_CTX_free(md_ctx);
    return rc == 1;
}

//--------------------------------------------------------------------------------------------------
// HS256 symmetric key signing and verification.

std::expected<SignResult, std::string /*error*/> hs256Sign(
    const std::string_view message,
    const ParsedKey& key)
{
    // Buffer to store the HMAC result
    auto result = std::make_unique<unsigned char[]>(EVP_MAX_MD_SIZE);
    unsigned int result_len = 0;

    // Create the HMAC.
    HMAC(
        EVP_sha256(),
        key.impl()->binaryKey.data(),
        key.impl()->binaryKey.size(),
        reinterpret_cast<const unsigned char*>(message.data()),
        message.size(),
        result.get(),
        &result_len);

    // Convert the result to a Base64URL encoded string.
    std::string signature = nx::utils::toBase64Url(
        std::string_view(reinterpret_cast<const char*>(result.get()), result_len));

    return SignResult{.alg = "HS256", .signature = signature};
}

bool hs256Verify(
    const std::string_view message,
    const std::string_view signature,
    const ParsedKey& key)
{
    // Sign the message with the same key
    auto signResult = hs256Sign(message, key);
    if (!signResult)
        return false;

    // Compare the provided signature with the newly generated one
    return signature == signResult->signature;
}

} // namespace nx::network::jwk
