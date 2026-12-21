/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2017 Broadband Forum
 * SPDX-FileCopyrightText: 2019-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

/*
 * Parts of this file are adapted from Broadband Forum meshComms
 * https://github.com/BroadbandForum/meshComms
 * under the BSD-2-Clause-Patent license.
 *
 *  Copyright (c) 2017, Broadband Forum
 *
 *  Redistribution and use in source and binary forms, with or without
 *  modification, are permitted provided that the following conditions are
 *  met:
 *
 *  1. Redistributions of source code must retain the above copyright
 *     notice, this list of conditions and the following disclaimer.
 *
 *  2. Redistributions in binary form must reproduce the above copyright
 *     notice, this list of conditions and the following disclaimer in the
 *     documentation and/or other materials provided with the distribution.
 *
 *  Subject to the terms and conditions of this license, each copyright
 *  holder and contributor hereby grants to those receiving rights under
 *  this license a perpetual, worldwide, non-exclusive, no-charge,
 *  royalty-free, irrevocable (except for failure to satisfy the
 *  conditions of this license) patent license to make, have made, use,
 *  offer to sell, sell, import, and otherwise transfer this software,
 *  where such license applies only to those patent claims, already
 *  acquired or hereafter acquired, licensable by such copyright holder or
 *  contributor that are necessarily infringed by:
 *
 *  (a) their Contribution(s) (the licensed copyrights of copyright holders
 *      and non-copyrightable additions of contributors, in source or binary
 *      form) alone; or
 *
 *  (b) combination of their Contribution(s) with the work of authorship to
 *      which such Contribution(s) was added by such copyright holder or
 *      contributor, if, at the time the Contribution is added, such addition
 *      causes such combination to be necessarily infringed. The patent
 *      license shall not apply to any other combinations which include the
 *      Contribution.
 *
 *  Except as expressly stated above, no rights or licenses from any
 *  copyright holder or contributor is granted under this license, whether
 *  expressly, by implication, estoppel or otherwise.
 *
 *  DISCLAIMER
 *
 *  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS
 *  IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 *  TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A
 *  PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 *  HOLDERS OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT,
 *  INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING,
 *  BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS
 *  OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
 *  ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR
 *  TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE
 *  USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH
 *  DAMAGE.
 */

#include <arpa/inet.h>
#include <cstddef>
#include <mapf/common/encryption.h>
#include <mapf/common/err.h>
#include <mapf/common/logger.h>

#include <cstring>
#include <memory>
#include <vector>

#include <openssl/crypto.h>
#if OPENSSL_VERSION_NUMBER < 0x30000000L
#include <openssl/cmac.h>
#else
#include <openssl/params.h>
#endif

#include "hmac_wrapper.h"

namespace mapf {
namespace encryption {

static bool generate_random_bytestream(uint8_t *buf, unsigned len)
{
    std::ifstream urandom("/dev/urandom");
    urandom.read(reinterpret_cast<char *>(buf), len);
    return urandom.good();
}

/**
  Diffie-Hellman group 5, see RFC3526
*/
const uint8_t diffie_hellman::dh1536_p[] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xC9, 0x0F, 0xDA, 0xA2, 0x21, 0x68, 0xC2, 0x34,
    0xC4, 0xC6, 0x62, 0x8B, 0x80, 0xDC, 0x1C, 0xD1, 0x29, 0x02, 0x4E, 0x08, 0x8A, 0x67, 0xCC, 0x74,
    0x02, 0x0B, 0xBE, 0xA6, 0x3B, 0x13, 0x9B, 0x22, 0x51, 0x4A, 0x08, 0x79, 0x8E, 0x34, 0x04, 0xDD,
    0xEF, 0x95, 0x19, 0xB3, 0xCD, 0x3A, 0x43, 0x1B, 0x30, 0x2B, 0x0A, 0x6D, 0xF2, 0x5F, 0x14, 0x37,
    0x4F, 0xE1, 0x35, 0x6D, 0x6D, 0x51, 0xC2, 0x45, 0xE4, 0x85, 0xB5, 0x76, 0x62, 0x5E, 0x7E, 0xC6,
    0xF4, 0x4C, 0x42, 0xE9, 0xA6, 0x37, 0xED, 0x6B, 0x0B, 0xFF, 0x5C, 0xB6, 0xF4, 0x06, 0xB7, 0xED,
    0xEE, 0x38, 0x6B, 0xFB, 0x5A, 0x89, 0x9F, 0xA5, 0xAE, 0x9F, 0x24, 0x11, 0x7C, 0x4B, 0x1F, 0xE6,
    0x49, 0x28, 0x66, 0x51, 0xEC, 0xE4, 0x5B, 0x3D, 0xC2, 0x00, 0x7C, 0xB8, 0xA1, 0x63, 0xBF, 0x05,
    0x98, 0xDA, 0x48, 0x36, 0x1C, 0x55, 0xD3, 0x9A, 0x69, 0x16, 0x3F, 0xA8, 0xFD, 0x24, 0xCF, 0x5F,
    0x83, 0x65, 0x5D, 0x23, 0xDC, 0xA3, 0xAD, 0x96, 0x1C, 0x62, 0xF3, 0x56, 0x20, 0x85, 0x52, 0xBB,
    0x9E, 0xD5, 0x29, 0x07, 0x70, 0x96, 0x96, 0x6D, 0x67, 0x0C, 0x35, 0x4E, 0x4A, 0xBC, 0x98, 0x04,
    0xF1, 0x74, 0x6C, 0x08, 0xCA, 0x23, 0x73, 0x27, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
};

const uint8_t diffie_hellman::dh1536_g[] = {0x02};

#if OPENSSL_VERSION_NUMBER < 0x30000000L
diffie_hellman::diffie_hellman() : m_dh(nullptr), m_pubkey(nullptr)
{
    MAPF_DBG("Generating DH keypair");

    m_dh = DH_new();
    if (!m_dh) {
        MAPF_ERR("Failed to allocate DH");
        return;
    }

    if (!generate_random_bytestream(m_nonce, sizeof(m_nonce))) {
        MAPF_ERR("Failed to generate nonce");
        return;
    }

    // Convert binary to BIGNUM format
    if (0 == DH_set0_pqg(m_dh, BN_bin2bn(dh1536_p, sizeof(dh1536_p), nullptr), NULL,
                         BN_bin2bn(dh1536_g, sizeof(dh1536_g), nullptr))) {
        MAPF_ERR("Failed to set DH pqg");
        return;
    }

    // Obtain key pair
    if (0 == DH_generate_key(m_dh)) {
        MAPF_ERR("Failed to generate DH key");
        return;
    }

    const BIGNUM *pub_key;
    DH_get0_key(m_dh, &pub_key, nullptr);

    m_pubkey_length = BN_num_bytes(pub_key);
    m_pubkey        = new uint8_t[m_pubkey_length];
    BN_bn2bin(pub_key, m_pubkey);
}

diffie_hellman::~diffie_hellman()
{
    delete[] m_pubkey;
    DH_free(m_dh);
}

bool diffie_hellman::compute_key(uint8_t *key, size_t &key_length, const uint8_t *remote_pubkey,
                                 size_t remote_pubkey_length) const
{
    if (!m_pubkey) {
        return false;
    }

    MAPF_DBG("Computing DH shared key");

    BIGNUM *pub_key = BN_bin2bn(remote_pubkey, remote_pubkey_length, NULL);
    if (!pub_key) {
        MAPF_ERR("Failed to set DH remote_pub_key");
        return 0;
    }

    // Compute the shared secret and save it in the output buffer
    if ((int)key_length < DH_size(m_dh)) {
        MAPF_ERR("Output buffer for DH shared key to small: ")
            << key_length << " < " << DH_size(m_dh);
        BN_clear_free(pub_key);
        return false;
    }
    int ret = DH_compute_key(key, pub_key, m_dh);
    BN_clear_free(pub_key);
    if (ret < 0) {
        MAPF_ERR("Failed to compute DH shared key");
        return false;
    }
    key_length = (size_t)ret;
    return true;
}
#else
diffie_hellman::diffie_hellman() : m_evp(nullptr), m_pubkey(nullptr)
{
    MAPF_DBG("Generating EVP keypair");

    std::unique_ptr<BIGNUM, decltype(&BN_free)> p(BN_bin2bn(dh1536_p, sizeof(dh1536_p), nullptr),
                                                  &BN_free);
    std::unique_ptr<BIGNUM, decltype(&BN_free)> g(BN_bin2bn(dh1536_g, sizeof(dh1536_g), nullptr),
                                                  &BN_free);

    // Create the OSSL_PARAM_BLD
    std::unique_ptr<OSSL_PARAM_BLD, decltype(&OSSL_PARAM_BLD_free)> paramBuild(
        OSSL_PARAM_BLD_new(), &OSSL_PARAM_BLD_free);
    if (!paramBuild.get()) {
        MAPF_ERR("Failed to create a new OSSL_PARAM_BLD");
        return;
    }

    // Set the prime and generator
    if (!OSSL_PARAM_BLD_push_BN(paramBuild.get(), OSSL_PKEY_PARAM_FFC_P, p.get()) ||
        !OSSL_PARAM_BLD_push_BN(paramBuild.get(), OSSL_PKEY_PARAM_FFC_G, g.get())) {
        MAPF_ERR("Failed to set prime and generator in OSSL_PARAM_BLD");
        return;
    }

    // Convert to OSSL_PARAM
    std::unique_ptr<OSSL_PARAM, decltype(&OSSL_PARAM_free)> param(
        OSSL_PARAM_BLD_to_param(paramBuild.get()), &OSSL_PARAM_free);
    if (!param.get()) {
        MAPF_ERR("Failed to convert OSSL_PARAM_BLD to OSSL_PARAM");
        return;
    }

    // Create the key context
    std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> keyCtx(
        EVP_PKEY_CTX_new_from_name(nullptr, "DHX", nullptr), &EVP_PKEY_CTX_free);
    if (!keyCtx.get()) {
        MAPF_ERR("Failed to create EVP_PKEY context");
        return;
    }

    // Initialize the context.
    if (EVP_PKEY_fromdata_init(keyCtx.get()) <= 0) {
        MAPF_ERR("Failed to initialize EVP_PKEY context");
        return;
    }
    // Create the domain parameter key.
    EVP_PKEY *domainParamKey = nullptr;
    if (EVP_PKEY_fromdata(keyCtx.get(), &domainParamKey, EVP_PKEY_KEY_PARAMETERS, param.get()) <=
        0) {
        MAPF_ERR("Failed to create EVP_PKEY");
        return;
    }

    // Create keypair
    std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> keyGenerationCtx(
        EVP_PKEY_CTX_new_from_pkey(nullptr, domainParamKey, nullptr), &EVP_PKEY_CTX_free);
    if (!keyGenerationCtx.get()) {
        MAPF_ERR("Failed to create keyGeneration context");
        return;
    }
    if (EVP_PKEY_keygen_init(keyGenerationCtx.get()) <= 0) {
        MAPF_ERR("Failed to initialize key generation");
        return;
    }
    if (EVP_PKEY_generate(keyGenerationCtx.get(), &m_evp) <= 0) {
        MAPF_ERR("Failed to generate DH key pair");
        return;
    }

    BIGNUM *pub_key = nullptr;
    if (EVP_PKEY_get_bn_param(m_evp, OSSL_PKEY_PARAM_PUB_KEY, &pub_key) != 1) {
        MAPF_ERR("Failed to get the public key");
        return;
    }

    m_pubkey_length = BN_num_bytes(pub_key);
    m_pubkey        = new uint8_t[m_pubkey_length];
    if (0 == BN_bn2bin(pub_key, m_pubkey)) {
        MAPF_ERR("Failed to convert public key");
        return;
    }
    BN_free(pub_key);

    if (RAND_bytes(m_nonce, sizeof(m_nonce)) != 1) {
        MAPF_ERR("Failed to generate nonce");
        return;
    }

    MAPF_INFO("EVP keypair generated");
}

diffie_hellman::~diffie_hellman()
{
    delete[] m_pubkey;
    if (m_evp != nullptr) {
        EVP_PKEY_free(m_evp);
    }
}

bool diffie_hellman::create_peer_EVPKey(
    const uint8_t *remote_pubkey, size_t remote_pubkey_length,
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> *peerPubKey) const
{

    std::unique_ptr<BIGNUM, decltype(&BN_free)> p(BN_bin2bn(dh1536_p, sizeof(dh1536_p), nullptr),
                                                  &BN_free);
    std::unique_ptr<BIGNUM, decltype(&BN_free)> g(BN_bin2bn(dh1536_g, sizeof(dh1536_g), nullptr),
                                                  &BN_free);

    std::unique_ptr<BIGNUM, decltype(&BN_clear_free)> bigNumPeerPublicKey(
        BN_bin2bn(remote_pubkey, remote_pubkey_length, nullptr), &BN_clear_free);
    if (!bigNumPeerPublicKey.get()) {
        MAPF_ERR("Failed to convert remote_pubkey to bignum");
        return false;
    }

    // Create the OSSL_PARAM_BLD.
    std::unique_ptr<OSSL_PARAM_BLD, decltype(&OSSL_PARAM_BLD_free)> paramBuild{
        OSSL_PARAM_BLD_new(), &OSSL_PARAM_BLD_free};
    if (!paramBuild.get()) {
        MAPF_ERR("Failed to allocate OSSL_PARAM builder");
        return false;
    }

    // Set public key, prime and generator
    if (!OSSL_PARAM_BLD_push_BN(paramBuild.get(), OSSL_PKEY_PARAM_PUB_KEY,
                                bigNumPeerPublicKey.get())) {
        MAPF_ERR("Failed to set public key to OSSL_PARAM builder");
        return false;
    }
    if (!OSSL_PARAM_BLD_push_BN(paramBuild.get(), OSSL_PKEY_PARAM_FFC_P, p.get()) ||
        !OSSL_PARAM_BLD_push_BN(paramBuild.get(), OSSL_PKEY_PARAM_FFC_G, g.get())) {
        MAPF_ERR("Failed to set p or g value in OSSL_PARAM builder");
        return false;
    }

    std::unique_ptr<OSSL_PARAM, decltype(&OSSL_PARAM_free)> param{
        OSSL_PARAM_BLD_to_param(paramBuild.get()), &OSSL_PARAM_free};
    if (!param.get()) {
        MAPF_ERR("Failed to create public key, OSSL_PARAM generation failed");
        return false;
    }

    std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> peerPublicKeyCtx{
        EVP_PKEY_CTX_new_from_name(nullptr, "DHX", nullptr), &EVP_PKEY_CTX_free};
    if (!peerPublicKeyCtx.get()) {
        MAPF_ERR("Failed to create public key, EVP_PKEY context generation failed");
        return false;
    }

    if (EVP_PKEY_fromdata_init(peerPublicKeyCtx.get()) <= 0) {
        MAPF_ERR("Failed to create public key, EVP_PKEY_fromdata_init failed");
        return false;
    }

    EVP_PKEY *tmp = nullptr;
    if (EVP_PKEY_fromdata(peerPublicKeyCtx.get(), &tmp, EVP_PKEY_PUBLIC_KEY, param.get()) <= 0) {
        MAPF_ERR("Failed to create public key, EVP_PKEY_fromdata failed");
        return false;
    }

    peerPubKey->reset(tmp);

    return true;
}

bool diffie_hellman::compute_key(uint8_t *key, size_t &key_length, const uint8_t *remote_pubkey,
                                 size_t remote_pubkey_length) const
{

    MAPF_DBG("Computing DH shared key");

    // Create remote EVP key from remote_pubkey
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> remoteEVPKey(EVP_PKEY_new(),
                                                                     &EVP_PKEY_free);
    if (!create_peer_EVPKey(remote_pubkey, remote_pubkey_length, &remoteEVPKey)) {
        MAPF_ERR("Failed to create public EVP key");
        return false;
    }

    std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> derivationCtx(
        EVP_PKEY_CTX_new(m_evp, nullptr), &EVP_PKEY_CTX_free);
    if (!derivationCtx) {
        MAPF_ERR("Failed to allocate key derivation context");
        return false;
    }

    if (EVP_PKEY_derive_init(derivationCtx.get()) <= 0) {
        MAPF_ERR("Failed to initialize key derivation context");
        return false;
    }

    if (EVP_PKEY_derive_set_peer(derivationCtx.get(), remoteEVPKey.get()) <= 0) {
        MAPF_ERR("Failed to set public key in EVP context");
        return false;
    }

    if (EVP_PKEY_derive(derivationCtx.get(), key, &key_length) <= 0) {
        MAPF_ERR("Failed to derrive shared key");
        return false;
    }
    if (key_length == 0) {
        MAPF_ERR("Failed to compute DH shared key, keylength is zero");
        return false;
    }

    return true;
}
#endif

bool create_iv(uint8_t *iv, unsigned iv_length)
{
    return generate_random_bytestream(iv, iv_length);
}

sha256::sha256() : m_ctx(EVP_MD_CTX_new())
{
    if (!EVP_DigestInit_ex(m_ctx, EVP_sha256(), NULL)) {
        MAPF_ERR("Failed to create sha256");
        EVP_MD_CTX_free(m_ctx);
        m_ctx = nullptr;
    }
}

sha256::~sha256() { EVP_MD_CTX_free(m_ctx); }

bool sha256::update(const uint8_t *message, size_t message_length)
{
    if (!m_ctx) {
        return false;
    }
    return EVP_DigestUpdate(m_ctx, message, message_length);
}

bool sha256::digest(uint8_t *digest)
{
    if (!m_ctx) {
        return false;
    }
    unsigned int digest_length = 32;
    return EVP_DigestFinal(m_ctx, digest, &digest_length);
}

bool aes_encrypt(const uint8_t *key, const uint8_t *iv, uint8_t *plaintext, int plen,
                 uint8_t *ciphertext, int &clen)
{
    EVP_CIPHER_CTX *ctx;
    int len;

    /* Verify that the ciphertext buffer has enough storage room
     * for block size alignment padding which will be added
     * during encryption, which is up to plen + cipher_block_size -1
     * for the update, and another cipher_block_size for the final one.
     */
    int padlen = 16 - (plen % 16);
    if (clen < plen + padlen) {
        LOG(ERROR) << "Insufficient room for padding in ciphertext buffer" << std::endl
                   << "plaintext len: " << plen << std::endl
                   << "ciphertext len: " << clen << std::endl
                   << "padlen: " << padlen;
        return false;
    }

    ctx = EVP_CIPHER_CTX_new();
    if (NULL == ctx) {
        MAPF_ERR("Failed to create context");
        return false;
    }

    if (EVP_EncryptInit_ex(ctx, EVP_aes_128_cbc(), NULL, key, iv) != 1) {
        MAPF_ERR("EVP_EncryptInit_ex Failed");
        EVP_CIPHER_CTX_free(ctx);
        return false;
    }

    /*
     * Provide the message to be encrypted, and obtain the encrypted output.
     * EVP_EncryptUpdate() encrypts inl bytes from the buffer in and writes
     * the encrypted version to out. The amount of data written depends on
     * the block alignment of the encrypted data: as a result the amount of
     * data written may be anything from zero bytes to
     * (inl + cipher_block_size - 1) so out should contain sufficient room.
     */
    if (EVP_EncryptUpdate(ctx, ciphertext, &len, plaintext, plen) != 1) {
        MAPF_ERR("EVP_EncryptUpdate Failed");
        EVP_CIPHER_CTX_free(ctx);
        return false;
    }

    if (EVP_EncryptFinal_ex(ctx, ciphertext + len, &clen) != 1) {
        MAPF_ERR("EVP_EncryptFinal_ex Failed. clen=" << clen);
        EVP_CIPHER_CTX_free(ctx);
        return false;
    }
    clen += len;

    EVP_CIPHER_CTX_free(ctx);
    return true;
}

bool aes_decrypt(const uint8_t *key, const uint8_t *iv, uint8_t *ciphertext, int clen,
                 uint8_t *plaintext, int &plen)
{
    EVP_CIPHER_CTX *ctx;
    int len;

    /*
     * The decrypt operation will fail if  the final block is not correctly formatted.
     * This check requires the output buffer to have sufficient room for this check
     * which is (inl + cipher_block_size), which is clen + 16 in this case (aes128).
     */
    if (plen < clen + 16) {
        LOG(ERROR) << "Insufficient room for final block (padding) format check";
        return false;
    }

    ctx = EVP_CIPHER_CTX_new();
    if (NULL == ctx) {
        MAPF_ERR("Failed to create context");
        return false;
    }

    if (EVP_DecryptInit_ex(ctx, EVP_aes_128_cbc(), NULL, key, iv) != 1) {
        MAPF_ERR("EVP_DecryptInit_ex Failed");
        EVP_CIPHER_CTX_free(ctx);
        return false;
    }

    if (EVP_DecryptUpdate(ctx, plaintext, &len, ciphertext, clen) != 1) {
        MAPF_ERR("EVP_DecryptUpdate Failed");
        EVP_CIPHER_CTX_free(ctx);
        return false;
    }
    plen = len;

    /*
     * Finalise the decryption. Further plaintext bytes may be written at
     * this stage.
     */
    if (EVP_DecryptFinal_ex(ctx, plaintext + plen, &len) != 1) {
        MAPF_ERR("EVP_DecryptFinal_ex Failed");
        EVP_CIPHER_CTX_free(ctx);
        return false;
    }
    plen += len;

    EVP_CIPHER_CTX_free(ctx);
    return true;
}

namespace {

constexpr size_t k_aes_block_size = 16;

#if OPENSSL_VERSION_NUMBER < 0x30000000L
/**
 * @brief Select the AES-CBC cipher used by CMAC for a key length.
 *
 * @param[in] key_len Key length in bytes (16, 24 or 32).
 * @return The matching EVP cipher, or nullptr for an unsupported length.
 */
const EVP_CIPHER *aes_cmac_cipher_for_key_len(size_t key_len)
{
    switch (key_len) {
    case 16:
        return EVP_aes_128_cbc();
    case 24:
        return EVP_aes_192_cbc();
    case 32:
        return EVP_aes_256_cbc();
    default:
        return nullptr;
    }
}
#endif

/**
 * @brief Select the AES-CTR cipher for a key length.
 *
 * @param[in] key_len Key length in bytes (16, 24 or 32).
 * @return The matching EVP cipher, or nullptr for an unsupported length.
 */
const EVP_CIPHER *aes_ctr_cipher_for_key_len(size_t key_len)
{
    switch (key_len) {
    case 16:
        return EVP_aes_128_ctr();
    case 24:
        return EVP_aes_192_ctr();
    case 32:
        return EVP_aes_256_ctr();
    default:
        return nullptr;
    }
}

#if OPENSSL_VERSION_NUMBER < 0x30000000L
/**
 * @brief Compute an AES-CMAC (RFC 4493) tag.
 *
 * @param[in] key AES key.
 * @param[in] key_len Key length in bytes (16, 24 or 32).
 * @param[in] data Input data; may be nullptr when @a data_len is 0.
 * @param[in] data_len Length of @a data in bytes.
 * @param[out] mac 16-byte tag.
 * @return true on success, false on invalid input or a crypto failure.
 */
bool aes_cmac(const uint8_t *key, size_t key_len, const uint8_t *data, size_t data_len,
              uint8_t *mac)
{
    const EVP_CIPHER *cipher = aes_cmac_cipher_for_key_len(key_len);
    if (!cipher || !key || !mac) {
        return false;
    }

    CMAC_CTX *ctx = CMAC_CTX_new();
    if (!ctx) {
        return false;
    }

    size_t mac_len = k_aes_block_size;
    const bool ok  = CMAC_Init(ctx, key, key_len, cipher, nullptr) == 1 &&
                    (data_len == 0 || CMAC_Update(ctx, data, data_len) == 1) &&
                    CMAC_Final(ctx, mac, &mac_len) == 1 && mac_len == k_aes_block_size;
    CMAC_CTX_free(ctx);
    return ok;
}
#else
/**
 * @brief Compute an AES-CMAC (RFC 4493) tag.
 *
 * @param[in] key AES key.
 * @param[in] key_len Key length in bytes (16, 24 or 32).
 * @param[in] data Input data; may be nullptr when @a data_len is 0.
 * @param[in] data_len Length of @a data in bytes.
 * @param[out] mac 16-byte tag.
 * @return true on success, false on invalid input or a crypto failure.
 */
bool aes_cmac(const uint8_t *key, size_t key_len, const uint8_t *data, size_t data_len,
              uint8_t *mac)
{
    const char *cipher_name = nullptr;
    switch (key_len) {
    case 16:
        cipher_name = "AES-128-CBC";
        break;
    case 24:
        cipher_name = "AES-192-CBC";
        break;
    case 32:
        cipher_name = "AES-256-CBC";
        break;
    default:
        return false;
    }

    std::unique_ptr<EVP_MAC, decltype(&EVP_MAC_free)> mac_impl(
        EVP_MAC_fetch(nullptr, "CMAC", nullptr), EVP_MAC_free);
    std::unique_ptr<EVP_MAC_CTX, decltype(&EVP_MAC_CTX_free)> ctx(EVP_MAC_CTX_new(mac_impl.get()),
                                                                  EVP_MAC_CTX_free);
    if (!mac_impl || !ctx || !key || !mac) {
        return false;
    }

    OSSL_PARAM params[3];
    params[0] = OSSL_PARAM_construct_utf8_string(OSSL_MAC_PARAM_CIPHER, (char *)cipher_name, 0);
    params[1] = OSSL_PARAM_construct_octet_string(OSSL_MAC_PARAM_KEY, (void *)key, key_len);
    params[2] = OSSL_PARAM_construct_end();

    size_t mac_len = k_aes_block_size;
    const bool ok  = EVP_MAC_init(ctx.get(), nullptr, 0, params) == 1 &&
                    (data_len == 0 || EVP_MAC_update(ctx.get(), data, data_len) == 1) &&
                    EVP_MAC_final(ctx.get(), mac, &mac_len, k_aes_block_size) == 1 &&
                    mac_len == k_aes_block_size;
    return ok;
}
#endif

/**
 * @brief Double a 16-byte block in GF(2^128) (RFC 5297 dbl()), in place.
 *
 * @param[in,out] block 16-byte block.
 */
void aes_siv_dbl(uint8_t *block)
{
    const uint8_t carry = block[0] & 0x80;
    for (size_t i = 0; i < k_aes_block_size - 1; ++i) {
        block[i] = static_cast<uint8_t>((block[i] << 1) | (block[i + 1] >> 7));
    }
    block[k_aes_block_size - 1] <<= 1;
    if (carry) {
        block[k_aes_block_size - 1] ^= 0x87;
    }
}

/**
 * @brief XOR a 16-byte block into another, in place.
 *
 * @param[in,out] dst 16-byte block that is modified.
 * @param[in] src 16-byte block to XOR in.
 */
void aes_siv_xor_block(uint8_t *dst, const uint8_t *src)
{
    for (size_t i = 0; i < k_aes_block_size; ++i) {
        dst[i] ^= src[i];
    }
}

/**
 * @brief XOR a buffer into the last bytes of another buffer (RFC 5297 xorend), in place.
 *
 * Does nothing if @a data_len is smaller than @a src_len.
 *
 * @param[in,out] data Buffer whose tail is modified.
 * @param[in] data_len Length of @a data in bytes.
 * @param[in] src Bytes to XOR in.
 * @param[in] src_len Length of @a src in bytes.
 */
void aes_siv_xor_end(uint8_t *data, size_t data_len, const uint8_t *src, size_t src_len)
{
    if (data_len < src_len) {
        return;
    }
    for (size_t i = 0; i < src_len; ++i) {
        data[data_len - src_len + i] ^= src[i];
    }
}

/**
 * @brief Pad data to one 16-byte block (RFC 5297 pad()): the data, then 0x80, then zeros.
 *
 * @param[out] pad 16-byte output block.
 * @param[in] data Data to pad; may be nullptr when @a data_len is 0.
 * @param[in] data_len Length of @a data in bytes; at most 16.
 */
void aes_siv_pad_block(uint8_t *pad, const uint8_t *data, size_t data_len)
{
    std::memset(pad, 0, k_aes_block_size);
    if (data_len > 0 && data) {
        std::memcpy(pad, data, data_len);
    }
    if (data_len < k_aes_block_size) {
        pad[data_len] = 0x80;
    }
}

/**
 * @brief Clear the two IV bits that RFC 5297 requires before AES-CTR.
 *
 * @param[in,out] iv 16-byte IV; the top bit of bytes 8 and 12 is cleared.
 */
void clear_siv_ctr_iv_bits(uint8_t iv[k_aes_block_size])
{
    iv[8] &= 0x7f;
    iv[12] &= 0x7f;
}

/**
 * @brief Compute the S2V synthetic IV (RFC 5297 section 2.4) over a list of elements.
 *
 * The last element is the plaintext; the others are associated data.
 *
 * @param[in] key S2V (CMAC) key.
 * @param[in] key_len Length of @a key in bytes (16, 24 or 32).
 * @param[in] num_elem Number of elements; 0 gives the S2V of the empty list.
 * @param[in] addr Pointer to each element.
 * @param[in] len Length of each element in bytes.
 * @param[out] mac 16-byte synthetic IV.
 * @return true on success, false on invalid input or a CMAC failure.
 */
bool aes_siv_s2v(const uint8_t *key, size_t key_len, size_t num_elem, const uint8_t *const *addr,
                 const size_t *len, uint8_t *mac)
{
    static const uint8_t zero[k_aes_block_size] = {};
    uint8_t tmp[k_aes_block_size];
    uint8_t tmp2[k_aes_block_size];

    if (!key || !mac) {
        return false;
    }

    if (num_elem == 0) {
        std::memcpy(tmp, zero, k_aes_block_size);
        tmp[k_aes_block_size - 1] = 1;
        return aes_cmac(key, key_len, tmp, sizeof(tmp), mac);
    }

    if (!aes_cmac(key, key_len, zero, sizeof(zero), tmp)) {
        return false;
    }

    for (size_t i = 0; i < num_elem - 1; ++i) {
        if (!aes_cmac(key, key_len, addr[i], len[i], tmp2)) {
            return false;
        }
        aes_siv_dbl(tmp);
        aes_siv_xor_block(tmp, tmp2);
    }

    const size_t last_idx = num_elem - 1;
    if (len[last_idx] >= k_aes_block_size) {
        std::vector<uint8_t> buf(addr[last_idx], addr[last_idx] + len[last_idx]);
        aes_siv_xor_end(buf.data(), buf.size(), tmp, k_aes_block_size);
        return aes_cmac(key, key_len, buf.data(), buf.size(), mac);
    }

    aes_siv_dbl(tmp);
    aes_siv_pad_block(tmp2, addr[last_idx], len[last_idx]);
    aes_siv_xor_block(tmp, tmp2);
    return aes_cmac(key, key_len, tmp, k_aes_block_size, mac);
}

/**
 * @brief Encrypt or decrypt a buffer in place with AES-CTR (the same operation for both).
 *
 * @param[in] key AES-CTR key.
 * @param[in] key_len Length of @a key in bytes (16, 24 or 32).
 * @param[in] iv 16-byte initial counter block.
 * @param[in,out] data Buffer to transform; may be nullptr when @a data_len is 0.
 * @param[in] data_len Length of @a data in bytes.
 * @return true on success, false on invalid input or a crypto failure.
 */
bool aes_siv_ctr_crypt(const uint8_t *key, size_t key_len, uint8_t iv[k_aes_block_size],
                       uint8_t *data, size_t data_len)
{
    const EVP_CIPHER *cipher = aes_ctr_cipher_for_key_len(key_len);
    if (!cipher || !key || !iv) {
        return false;
    }
    if (data_len > 0 && !data) {
        return false;
    }

    std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> ctx(EVP_CIPHER_CTX_new(),
                                                                        EVP_CIPHER_CTX_free);
    if (!ctx) {
        return false;
    }

    int out_len = 0;
    if (EVP_EncryptInit_ex(ctx.get(), cipher, nullptr, key, iv) != 1) {
        return false;
    }

    if (data_len == 0) {
        return true;
    }

    if (EVP_EncryptUpdate(ctx.get(), data, &out_len, data, static_cast<int>(data_len)) != 1) {
        return false;
    }

    int final_len = 0;
    return EVP_EncryptFinal_ex(ctx.get(), data + out_len, &final_len) == 1;
}

} // namespace

bool aes_siv_encrypt(const uint8_t *key, size_t key_len, const uint8_t *plain, size_t plain_len,
                     const uint8_t **ad, const size_t *ad_len, size_t ad_count,
                     std::vector<uint8_t> &out)
{
    if (!key || (key_len != 32 && key_len != 48 && key_len != 64)) {
        return false;
    }
    if (plain_len > 0 && !plain) {
        return false;
    }

    const size_t half_len = key_len / 2;
    const uint8_t *k1     = key;
    const uint8_t *k2     = key + half_len;

    std::vector<const uint8_t *> s2v_addr;
    std::vector<size_t> s2v_len;
    s2v_addr.reserve(ad_count + 1);
    s2v_len.reserve(ad_count + 1);
    for (size_t i = 0; i < ad_count; ++i) {
        s2v_addr.push_back(ad ? ad[i] : nullptr);
        s2v_len.push_back(ad_len ? ad_len[i] : 0);
    }
    s2v_addr.push_back(plain);
    s2v_len.push_back(plain_len);

    uint8_t iv[k_aes_block_size];
    if (!aes_siv_s2v(k1, half_len, s2v_addr.size(), s2v_addr.data(), s2v_len.data(), iv)) {
        MAPF_ERR("AES-SIV S2V failed during encryption");
        return false;
    }

    out.assign(k_aes_block_size + plain_len, 0);
    std::memcpy(out.data(), iv, k_aes_block_size);
    if (plain_len > 0) {
        std::memcpy(out.data() + k_aes_block_size, plain, plain_len);
    }

    uint8_t ctr_iv[k_aes_block_size];
    std::memcpy(ctr_iv, iv, k_aes_block_size);
    clear_siv_ctr_iv_bits(ctr_iv);
    if (!aes_siv_ctr_crypt(k2, half_len, ctr_iv, out.data() + k_aes_block_size, plain_len)) {
        out.clear();
        MAPF_ERR("AES-SIV CTR encryption failed");
        return false;
    }

    return true;
}

bool aes_siv_decrypt(const uint8_t *key, size_t key_len, const uint8_t *wrapped, size_t wrapped_len,
                     const uint8_t **ad, const size_t *ad_len, size_t ad_count,
                     std::vector<uint8_t> &plain)
{
    // Empty plaintext still carries a full SIV tag and must be authenticated below.
    if (!key || !wrapped || wrapped_len < k_aes_block_size ||
        (key_len != 32 && key_len != 48 && key_len != 64)) {
        return false;
    }

    const size_t half_len = key_len / 2;
    const uint8_t *k1     = key;
    const uint8_t *k2     = key + half_len;

    const size_t crypt_len = wrapped_len - k_aes_block_size;
    plain.assign(crypt_len, 0);
    if (crypt_len > 0) {
        std::memcpy(plain.data(), wrapped + k_aes_block_size, crypt_len);
    }

    uint8_t ctr_iv[k_aes_block_size];
    std::memcpy(ctr_iv, wrapped, k_aes_block_size);
    clear_siv_ctr_iv_bits(ctr_iv);
    if (!aes_siv_ctr_crypt(k2, half_len, ctr_iv, plain.data(), crypt_len)) {
        plain.clear();
        MAPF_ERR("AES-SIV CTR decryption failed");
        return false;
    }

    std::vector<const uint8_t *> s2v_addr;
    std::vector<size_t> s2v_len;
    s2v_addr.reserve(ad_count + 1);
    s2v_len.reserve(ad_count + 1);
    for (size_t i = 0; i < ad_count; ++i) {
        s2v_addr.push_back(ad ? ad[i] : nullptr);
        s2v_len.push_back(ad_len ? ad_len[i] : 0);
    }
    s2v_addr.push_back(plain.data());
    s2v_len.push_back(crypt_len);

    uint8_t check[k_aes_block_size];
    if (!aes_siv_s2v(k1, half_len, s2v_addr.size(), s2v_addr.data(), s2v_len.data(), check)) {
        plain.clear();
        MAPF_ERR("AES-SIV S2V failed during decryption");
        return false;
    }

    if (CRYPTO_memcmp(check, wrapped, k_aes_block_size) != 0) {
        plain.clear();
        MAPF_ERR("AES-SIV authentication tag mismatch");
        return false;
    }

    return true;
}

void copy_pubkey(const diffie_hellman &dh, uint8_t *dest)
{
    int padding = dh.max_pubkey_length - dh.pubkey_length();
    mapf_assert(padding >= 0);
    std::fill_n(dest, padding, 0);
    std::copy_n(dh.pubkey(), dh.pubkey_length(), dest + padding);
}

void wps_calculate_keys(const diffie_hellman &dh, const uint8_t *remote_pubkey,
                        size_t remote_pubkey_length, const uint8_t *m1_nonce, const uint8_t *mac,
                        const uint8_t *m2_nonce, uint8_t *authkey, uint8_t *keywrapkey)
{
    uint8_t shared_secret[192];
    size_t shared_secret_length = sizeof(shared_secret);

    dh.compute_key(shared_secret, shared_secret_length, remote_pubkey, remote_pubkey_length);
    // Zero pad the remaining part
    std::fill(shared_secret + shared_secret_length, shared_secret + sizeof(shared_secret), 0);

    sha256 sha;
    sha.update(shared_secret, shared_secret_length);

    uint8_t key[32];
    sha.digest(key);

    hmac_wrapper hmac(key, sizeof(key));
    hmac.update(m1_nonce, 16);
    hmac.update(mac, 6);
    hmac.update(m2_nonce, 16);

    uint8_t kdk[32];
    hmac.digest(kdk, 32);

    // Finally, take "kdk" and using a function provided in the "Wi-Fi
    // simple configuration" standard, obtain THREE KEYS that we will use
    // later ("authkey", "keywrapkey" and "emsk")
    union {
        struct {
            uint8_t authkey[32];
            uint8_t keywrapkey[16];
            // cppcheck-suppress unusedStructMember
            uint8_t emsk[32];
        } keys;
        uint8_t buf[3][32];
    } keys;

    // This is the key derivation function used in the WPS standard to obtain a
    // final hash that is later used for encryption.
    //
    // The output is stored in the memory buffer pointed by 'res', which must be
    // "SHA256_MAC_LEN" bytes long (ie. 're_len' must always be "SHA256_MAC_LEN",
    // even if it is an input argument)

    uint32_t kdf_key_length = htonl(sizeof(keys.keys) * 8);

    std::string personalization_string("Wi-Fi Easy and Secure Key Derivation");
    for (unsigned iter = 1; iter < sizeof(keys) / 32; iter++) {
        uint32_t kdf_iter = htonl(iter);

        hmac_wrapper hmac_iter(kdk, sizeof(kdk));
        hmac_iter.update(reinterpret_cast<const uint8_t *>(&kdf_iter), sizeof(kdf_iter));
        hmac_iter.update(reinterpret_cast<const uint8_t *>(personalization_string.data()),
                         personalization_string.length());
        hmac_iter.update(reinterpret_cast<const uint8_t *>(&kdf_key_length),
                         sizeof(kdf_key_length));
        static_assert(sizeof(keys.buf[1]) == 32, "Correct size");
        hmac_iter.digest(keys.buf[iter - 1], 32);
    }
    std::copy(keys.keys.authkey, keys.keys.authkey + sizeof(keys.keys.authkey), authkey);
    std::copy(keys.keys.keywrapkey, keys.keys.keywrapkey + sizeof(keys.keys.keywrapkey),
              keywrapkey);
}

bool kwa_compute(const uint8_t *authkey, uint8_t *data, uint32_t data_len, uint8_t *kwa)
{
    uint8_t hmac_[32];
    hmac_wrapper hmac_kwa(authkey, 32);
    if (!hmac_kwa.update(data, data_len))
        return false;
    if (!hmac_kwa.digest(hmac_, 32))
        return false;
    std::copy_n(hmac_, 8, kwa);
    return true;
}

} // namespace encryption
} // namespace mapf
