// Copyright 2018-present Network Optix, Inc. Licensed under MPL 2.0: www.mozilla.org/MPL/2.0/

#include <gtest/gtest.h>

#include <nx/utils/auth/utils.h>
#include <nx/utils/cryptographic_hash.h>

namespace nx::utils::test {

static std::string hashHex(QnCryptographicHash::Algorithm algorithm, const QByteArray& data)
{
    return QnCryptographicHash::hash(data, algorithm).toHex().toStdString();
}

TEST(CryptographicHash, known_digests)
{
    EXPECT_EQ("900150983cd24fb0d6963f7d28e17f72", hashHex(QnCryptographicHash::Md5, "abc"));
    EXPECT_EQ(
        "a9993e364706816aba3e25717850c26c9cd0d89d",
        hashHex(QnCryptographicHash::Sha1, "abc"));
    EXPECT_EQ(
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
        hashHex(QnCryptographicHash::Sha256, "abc"));
    EXPECT_EQ("900150983cd24fb0d6963f7d28e17f72", md5(std::string_view("abc")));
}

TEST(CryptographicHash, copy_and_reset_keep_the_state)
{
    QnCryptographicHash hash(QnCryptographicHash::Sha256);
    hash.addData("a");
    QnCryptographicHash copy(hash);
    copy.addData("bc");
    EXPECT_EQ(QnCryptographicHash::hash("abc", QnCryptographicHash::Sha256), copy.result());

    hash.reset();
    hash.addData("abc");
    EXPECT_EQ(copy.result(), hash.result());
}

TEST(Hmac, known_values)
{
    using namespace nx::utils::auth;

    EXPECT_EQ(
        "fbdb1d1b18aa6c08324b7d64b71fb76370690e1d",
        hmacSha1("", "").toByteArray().toHex().toStdString());
    EXPECT_EQ(
        "b613679a0814d9ec772f95d778c35fc5ff1697c493715653c6c712144292c5ad",
        hmacSha256("", "").toByteArray().toHex().toStdString());
    EXPECT_EQ(
        "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8",
        hmacSha256("key", "The quick brown fox jumps over the lazy dog")
            .toByteArray()
            .toHex()
            .toStdString());
    EXPECT_EQ(hmacSha1("key", "abc"), hmacSha1("key", std::vector<std::string_view>{"a", "bc"}));
}

} // namespace nx::utils::test
