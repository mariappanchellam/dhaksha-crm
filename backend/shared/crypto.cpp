#include "crypto.h"

#include <QRandomGenerator>
#include <QVarLengthArray>

#include <cstdlib>

extern "C" {
#include "monocypher.h"
}

namespace dcrypto {

namespace {
const char kSaltDomain[] = "dhaksha-inventory/v1/salt:";
constexpr uint32_t kArgonBlocks = 32 * 1024; // 32 MiB (1 block = 1 KiB)
constexpr uint32_t kArgonPasses = 3;

const uint8_t *u8(const QByteArray &b) { return reinterpret_cast<const uint8_t *>(b.constData()); }
uint8_t *u8(QByteArray &b) { return reinterpret_cast<uint8_t *>(b.data()); }
} // namespace

void KeyPair::wipe()
{
    if (!secretKey.isEmpty())
        crypto_wipe(secretKey.data(), size_t(secretKey.size()));
    secretKey.clear();
    publicKey.clear();
}

QString normalizeUsername(const QString &username)
{
    return username.trimmed().toLower();
}

QByteArray hash(const QByteArray &data, int size)
{
    QByteArray out(size, Qt::Uninitialized);
    crypto_blake2b(u8(out), size_t(size), u8(data), size_t(data.size()));
    return out;
}

QByteArray randomBytes(int count)
{
    QByteArray out(count, Qt::Uninitialized);
    auto *rng = QRandomGenerator::system(); // OS CSPRNG
    for (int i = 0; i < count; ++i)
        out[i] = char(rng->bounded(256));
    return out;
}

KeyPair deriveKeyPair(const QString &username, const QString &password)
{
    KeyPair keys;
    // The salt makes two users with the same password get different keys.
    const QByteArray salt = hash(QByteArray(kSaltDomain) + normalizeUsername(username).toUtf8(), 16);
    QByteArray pass = password.toUtf8();

    void *workArea = std::malloc(size_t(kArgonBlocks) * 1024);
    if (!workArea)
        return keys;

    crypto_argon2_config config{CRYPTO_ARGON2_ID, kArgonBlocks, kArgonPasses, 1};
    crypto_argon2_inputs inputs{u8(pass), u8(salt), uint32_t(pass.size()), uint32_t(salt.size())};
    uint8_t seed[32];
    crypto_argon2(seed, sizeof seed, workArea, config, inputs, crypto_argon2_no_extras);
    std::free(workArea);

    keys.secretKey.resize(64);
    keys.publicKey.resize(32);
    crypto_eddsa_key_pair(u8(keys.secretKey), u8(keys.publicKey), seed); // also wipes seed
    crypto_wipe(pass.data(), size_t(pass.size()));
    return keys;
}

QByteArray sign(const KeyPair &keys, const QByteArray &message)
{
    if (!keys.isValid())
        return {};
    QByteArray sig(64, Qt::Uninitialized);
    crypto_eddsa_sign(u8(sig), u8(keys.secretKey), u8(message), size_t(message.size()));
    return sig;
}

bool verify(const QByteArray &publicKey, const QByteArray &message, const QByteArray &signature)
{
    if (publicKey.size() != 32 || signature.size() != 64)
        return false;
    return crypto_eddsa_check(u8(signature), u8(publicKey), u8(message), size_t(message.size())) == 0;
}

QString fingerprint(const QByteArray &publicKey)
{
    const QByteArray hex = hash(publicKey, 8).toHex().toUpper();
    QString out;
    for (int i = 0; i < hex.size(); i += 4) {
        if (i)
            out += QLatin1Char('-');
        out += QString::fromLatin1(hex.mid(i, 4));
    }
    return out;
}

QByteArray registerMessage(const QString &username, const QByteArray &publicKey)
{
    return "dhaksha-inventory/v1/register\n" + normalizeUsername(username).toUtf8() + "\n" + publicKey.toBase64();
}

QByteArray loginMessage(const QString &username, const QByteArray &nonce)
{
    return "dhaksha-inventory/v1/login\n" + normalizeUsername(username).toUtf8() + "\n" + nonce.toBase64();
}

QByteArray requestMessage(const QString &username, const QByteArray &payloadJson)
{
    return "dhaksha-inventory/v1/request\n" + normalizeUsername(username).toUtf8() + "\n" + payloadJson;
}

} // namespace dcrypto
