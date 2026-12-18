// Dhaksha Inventory - shared cryptography helpers (used by BOTH server and client).
//
// Algorithms (all provided by the vendored Monocypher library):
//   * Argon2id  - turns "username + password" into a 32 byte secret seed (client only)
//   * EdDSA     - Ed25519-curve signatures (BLAKE2b variant): key pair, sign, verify
//   * BLAKE2b   - hashing (session-token hashes, key fingerprints)
//
// See docs/PUBLIC_KEY_AUTH.md for the full explanation of how these fit together.
#pragma once

#include <QByteArray>
#include <QString>

namespace dcrypto {

struct KeyPair {
    QByteArray secretKey; // 64 bytes - NEVER leaves the client device
    QByteArray publicKey; // 32 bytes - stored on the server
    bool isValid() const { return secretKey.size() == 64 && publicKey.size() == 32; }
    void wipe();
};

// Client side: derive the key pair from the user's credentials.
// Slow on purpose (Argon2id, 32 MiB, 3 passes) to resist password guessing.
KeyPair deriveKeyPair(const QString &username, const QString &password);

// Signature = 64 bytes. Only the holder of secretKey can produce it.
QByteArray sign(const KeyPair &keys, const QByteArray &message);

// Anyone holding the public key can check a signature.
bool verify(const QByteArray &publicKey, const QByteArray &message, const QByteArray &signature);

QByteArray hash(const QByteArray &data, int size = 32);
QByteArray randomBytes(int count);            // cryptographically secure
QString fingerprint(const QByteArray &publicKey); // short human readable id of a key
QString normalizeUsername(const QString &username);

// The exact byte strings that get signed. Each has a distinct prefix
// ("domain separation") so a signature made for one purpose can never be
// replayed for another purpose.
QByteArray registerMessage(const QString &username, const QByteArray &publicKey);
QByteArray loginMessage(const QString &username, const QByteArray &nonce);
QByteArray requestMessage(const QString &username, const QByteArray &payloadJson);

} // namespace dcrypto
