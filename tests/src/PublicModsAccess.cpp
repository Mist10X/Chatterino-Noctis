// SPDX-License-Identifier: MIT
#include "common/network/PublicModsAccess.hpp"
#include "common/network/PublicServerAccess.hpp"
#include "Test.hpp"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QUuid>
#include <openssl/evp.h>

#include <memory>

namespace chatterino::noctis::modsaccess {
namespace {

const QString INSTALLATION = "8933ba29-e490-4737-9827-325e06f72494";
const QString NONCE = "e63251b6-3e89-45ce-8f06-c3ff6fc2be29";
const auto PUBLIC_KEY = QByteArray::fromHex(
    "03a107bff3ce10be1d70dd18e74bc09967e4d6309ba50d5f1ddc8664125531b8");

QJsonObject decisionPayload()
{
    return {{"version", 1}, {"installation_id", INSTALLATION}, {"nonce", NONCE},
            {"installation_blocked", false}, {"revoked_twitch_ids", QJsonArray{"314"}}};
}

QByteArray signedEnvelope(const QJsonObject &payload)
{
    // Deterministic isolated test key. The server release key is provisioned
    // separately and never appears in tests or client source.
    const auto seed = QByteArray::fromHex(
        "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
    const std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
        EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr,
            reinterpret_cast<const unsigned char *>(seed.constData()), seed.size()),
        EVP_PKEY_free);
    const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(
        EVP_MD_CTX_new(), EVP_MD_CTX_free);
    const auto bytes = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    QByteArray signature(64, '\0');
    size_t length = signature.size();
    if (!key || !context ||
        EVP_DigestSignInit(context.get(), nullptr, nullptr, nullptr, key.get()) != 1 ||
        EVP_DigestSign(context.get(), reinterpret_cast<unsigned char *>(signature.data()), &length,
            reinterpret_cast<const unsigned char *>(bytes.constData()), bytes.size()) != 1 ||
        length != 64)
        return {};
    return QJsonDocument(QJsonObject{
        {"payload", QString::fromLatin1(bytes.toBase64())},
        {"signature", QString::fromLatin1(signature.toBase64())},
    }).toJson(QJsonDocument::Compact);
}

}  // namespace

TEST(PublicModsAccess, InstallationIsStableAndInvalidIdentityIsNotReplaced)
{
    QTemporaryDir one;
    QTemporaryDir another;
    ASSERT_TRUE(one.isValid() && another.isValid());
    const auto first = loadInstallationId(one.path());
    ASSERT_FALSE(QUuid(first).isNull());
    EXPECT_EQ(loadInstallationId(one.path()), first);
    EXPECT_NE(loadInstallationId(another.path()), first);
    EXPECT_TRUE(loadInstallationId(QDir(one.path()).filePath("missing")).isEmpty());

    QFile file(QDir(one.path()).filePath("noctis-mods-installation-id"));
    ASSERT_TRUE(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    ASSERT_EQ(file.write("invalid"), 7);
    file.close();
    EXPECT_TRUE(loadInstallationId(one.path()).isEmpty());
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    EXPECT_EQ(file.readAll(), "invalid");
}

TEST(PublicModsAccess, ProofAgreesWithServerProtocol)
{
    PublicServerCredential credential{
        "aa25dbd6-2a19-4abf-b917-25d3f9880830", QByteArray(43, 'A'), "271", 3};
    EXPECT_EQ(requestProof(credential, INSTALLATION, NONCE),
              "f190b6871b22facb33b085640d149e82fbeb9e0df0bf45688204c6a118abfa45");
    EXPECT_NE(requestProof(credential, INSTALLATION, NONCE),
              requestProof(credential, NONCE, INSTALLATION));
    credential.key.clear();
    EXPECT_TRUE(requestProof(credential, INSTALLATION, NONCE).isEmpty());
}

TEST(PublicModsAccess, InvalidReplyNeverClearsAnInstallationOrAccountDenial)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto path = directory.path();
    auto cache = readDecisionCache(path, PUBLIC_KEY, INSTALLATION);
    const auto persist = [&](const QJsonObject &payload) {
        const auto envelope = signedEnvelope(payload);
        const auto verified = verifyDecision(envelope, PUBLIC_KEY, INSTALLATION, NONCE);
        ASSERT_TRUE(verified);
        cache.apply({verified, envelope}, path);
        cache = readDecisionCache(path, PUBLIC_KEY, INSTALLATION);
        ASSERT_TRUE(cache.last);
    };
    auto payload = decisionPayload();
    persist(payload);
    cache.apply({}, path);
    EXPECT_FALSE(cache.allows("314"));
    EXPECT_TRUE(cache.allows("271"));

    payload["installation_blocked"] = true;
    persist(payload);
    cache.apply({}, path);
    EXPECT_FALSE(cache.allows("314"));
    EXPECT_FALSE(cache.allows("271"));

    payload["installation_blocked"] = false;
    persist(payload);
    EXPECT_FALSE(cache.allows("314"));
    EXPECT_TRUE(cache.allows("271"));
    payload["revoked_twitch_ids"] = QJsonArray{};
    persist(payload);
    EXPECT_TRUE(cache.allows("314"));
    EXPECT_TRUE(cache.allows("271"));

    EXPECT_FALSE(readDecisionCache(path, PUBLIC_KEY, NONCE).allows("314"));
    ASSERT_TRUE(QFile::remove(QDir(path).filePath("noctis-mods-last-decision.json")));
    EXPECT_FALSE(readDecisionCache(path, PUBLIC_KEY, INSTALLATION).allows("314"));
}

TEST(PublicModsAccess, FirstGrantRequiresSignedDecisionAndDenialsSurviveRestart)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    auto offline = readDecisionCache(directory.path(), PUBLIC_KEY, INSTALLATION);
    EXPECT_FALSE(offline.last);
    EXPECT_FALSE(offline.allows("314"));
    EXPECT_FALSE(offline.allows({}));

    const auto envelope = signedEnvelope(decisionPayload());
    offline.apply({verifyDecision(envelope, PUBLIC_KEY, INSTALLATION, NONCE), envelope},
                  directory.path());
    const auto restarted = readDecisionCache(directory.path(), PUBLIC_KEY, INSTALLATION);
    EXPECT_FALSE(restarted.allows("314"));
    EXPECT_TRUE(restarted.allows("271"));
    EXPECT_FALSE(readDecisionCache(directory.path(), {}, INSTALLATION).allows("314"));
}

TEST(PublicModsAccess, IdenticalPolicyWithFreshNonceKeepsDurableDecision)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto path = directory.path();
    auto cache = readDecisionCache(path, PUBLIC_KEY, INSTALLATION);
    auto payload = decisionPayload();
    const auto initial = signedEnvelope(payload);
    cache.apply({verifyDecision(initial, PUBLIC_KEY, INSTALLATION, NONCE), initial}, path);
    ASSERT_TRUE(cache.last);

    const auto freshNonce = QUuid::createUuid().toString(QUuid::WithoutBraces);
    payload["nonce"] = freshNonce;
    const auto newer = signedEnvelope(payload);
    ASSERT_NE(initial, newer);
    cache.apply({verifyDecision(newer, PUBLIC_KEY, INSTALLATION, freshNonce), newer}, path);

    QFile file(QDir(path).filePath("noctis-mods-last-decision.json"));
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    EXPECT_EQ(file.readAll(), initial);
    EXPECT_FALSE(cache.allows("314"));
}

TEST(PublicModsAccess, SignedDecisionIsBoundToCurrentInstallationAndNonce)
{
    const auto envelope = signedEnvelope(decisionPayload());
    const auto decision = verifyDecision(envelope, PUBLIC_KEY, INSTALLATION, NONCE);
    ASSERT_TRUE(decision);
    EXPECT_FALSE(decision->allows("314"));
    EXPECT_TRUE(decision->allows("271"));
    EXPECT_FALSE(decision->allows("0"));
    EXPECT_FALSE(verifyDecision(envelope, PUBLIC_KEY, NONCE, NONCE));
    EXPECT_FALSE(verifyDecision(envelope, PUBLIC_KEY, INSTALLATION, INSTALLATION));
    EXPECT_FALSE(verifyDecision(envelope, QByteArray(32, '\0'), INSTALLATION, NONCE));
    auto tampered = QJsonDocument::fromJson(envelope).object();
    tampered["signature"] = tampered["signature"].toString().chopped(1);
    EXPECT_FALSE(verifyDecision(QJsonDocument(tampered).toJson(), PUBLIC_KEY, INSTALLATION, NONCE));
}

TEST(PublicModsAccess, InstallationBlockOverridesAccountsAndPayloadIsBounded)
{
    auto payload = decisionPayload();
    payload["installation_blocked"] = true;
    auto decision = verifyDecision(signedEnvelope(payload), PUBLIC_KEY, INSTALLATION, NONCE);
    ASSERT_TRUE(decision);
    EXPECT_FALSE(decision->allows("271"));
    payload["installation_blocked"] = "true";
    EXPECT_FALSE(verifyDecision(signedEnvelope(payload), PUBLIC_KEY, INSTALLATION, NONCE));
    payload["installation_blocked"] = false;

    for (const auto &ids : {QJsonArray{"314", "271"}, QJsonArray{"314", "314"},
                            QJsonArray{314}, QJsonArray{"00314"}, QJsonArray{"0"}})
    {
        payload["revoked_twitch_ids"] = ids;
        EXPECT_FALSE(verifyDecision(signedEnvelope(payload), PUBLIC_KEY, INSTALLATION, NONCE));
    }

    QJsonArray many;
    for (int i = 0; i < 1024; ++i)
        many.append("1000000000000000" + QStringLiteral("%1").arg(i, 4, 10, QChar('0')));
    payload["revoked_twitch_ids"] = many;
    decision = verifyDecision(signedEnvelope(payload), PUBLIC_KEY, INSTALLATION, NONCE);
    ASSERT_TRUE(decision);
    EXPECT_EQ(decision->revokedTwitchIds.size(), 1024);
    many.append("10000000000000001024");
    payload["revoked_twitch_ids"] = many;
    EXPECT_FALSE(verifyDecision(signedEnvelope(payload), PUBLIC_KEY, INSTALLATION, NONCE));
}

TEST(PublicModsAccess, PythonServerWireFixture)
{
    const auto path = qEnvironmentVariable("NOCTIS_MODS_WIRE_TEST_FIXTURE");
    if (path.isEmpty())
        GTEST_SKIP() << "Optional loopback server wire fixture not supplied";
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    const auto fixture = QJsonDocument::fromJson(file.readAll()).object();
    const auto steps = fixture.value("steps").toArray();
    ASSERT_EQ(steps.size(), 5);
    ASSERT_EQ(QByteArray::fromHex(fixture.value("fixture_public_key_hex").toString().toLatin1()),
              PUBLIC_KEY);
    const bool allow314[] = {false, false, false, false, true};
    const bool allow271[] = {true, false, true, true, true};
    for (qsizetype i = 0; i < steps.size(); ++i)
    {
        const auto step = steps.at(i).toObject();
        const auto request = step.value("request").toObject();
        const auto bytes = QJsonDocument(step.value("response").toObject()).toJson(QJsonDocument::Compact);
        const auto decision = verifyDecision(bytes, PUBLIC_KEY,
            request.value("installation_id").toString(), request.value("nonce").toString());
        ASSERT_TRUE(decision) << i;
        EXPECT_EQ(decision->allows("314"), allow314[i]) << i;
        EXPECT_EQ(decision->allows("271"), allow271[i]) << i;
    }
}

}  // namespace chatterino::noctis::modsaccess
