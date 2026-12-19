/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2025 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _BWL_STA_DPP_ENROLLEE_H_
#define _BWL_STA_DPP_ENROLLEE_H_

#include <bwl/sta_wlan_hal_types.h>

#include <cstdint>
#include <string>
#include <vector>

namespace bwl {
namespace sta_dpp {

/** @brief Read-only snapshot for role-driven bootstrap registration. */
struct sPreparationState {
    bool endpoint_enabled = false; ///< EndPoint Enable.
    bool dpp_enabled      = false; ///< EndPoint DPP Enable.
    std::string role;              ///< EndPoint DPP Role.
};

/** @brief One GeneratedURI entry of the endpoint. */
struct sGeneratedUri {
    uint32_t id = 0; ///< wpa_supplicant bootstrap ID; 0 = not in the running supplicant.
    std::string uri; ///< Bootstrapping URI ("DPP:...").
};

/** @brief Result of a bootstrap validation. An unavailable read is never a confirmed loss. */
enum class eBootstrapValidation {
    VALID,      ///< The running supplicant still holds the ID with the URI.
    INVALID,    ///< The cached registration is invalid or lost: register again.
    UNAVAILABLE ///< Could not tell: keep the registration and check again later.
};

/**
 * @brief Owned bootstrap registration of one radio.
 *
 * Survives HAL reattachment, but not a channel-policy change.
 */
struct sBootstrapRegistration {
    uint64_t generation = 0;         ///< HAL attachment generation last observed.
    std::string chan_list;           ///< URI channel list ("115/36,40,124/149"); empty = none.
    uint32_t id = 0;                 ///< Registered bootstrap ID; 0 = not registered.
    std::string uri;                 ///< Registered URI.
    bool validation_required = true; ///< The ID must be validated before it is used.

    /**
     * @brief Record the current HAL attachment and requested channel list.
     *
     * A changed list drops the registration (ID and URI). A changed list or attachment
     * generation requires a new validation.
     *
     * @param[in] attachment_generation Current HAL attachment generation.
     * @param[in] list Requested URI channel list.
     * @return True only when the requested channel list changed.
     */
    bool observe_attachment(uint64_t attachment_generation, const std::string &list);
};

/** @brief Result of registering the enrollee bootstrap key. */
struct sBootstrapResult {
    bool ok     = false; ///< True on success.
    uint32_t id = 0;     ///< Bootstrap ID returned by GenerateBootstrapURI.
    std::string uri;     ///< URI read from the GeneratedURI row holding that ID.
    std::string error;   ///< Reason on failure. Never contains the key.
};

/** @brief Enrollee progress reported by the EndPoint supplicant. Never carries credentials. */
enum class eEnrolleeEvent {
    NONE,                 ///< Not an Enrollee progress line, or an ignored frame.
    AUTH_REQUEST_RX,      ///< DPP-RX type=0: Auth Request, reported before the own key check.
    AUTH_REQUEST_IGNORED, ///< DPP-FAIL "... - ignore message": the Auth Request was not for us.
    CHIRP_TX,             ///< DPP-TX type=13: Presence Announcement sent, once per chirp channel.
    CHIRP_STOPPED,        ///< DPP-CHIRP-STOPPED: pass done, or stopped by a received Auth Request.
    AUTH_SUCCESS,         ///< DPP-AUTH-SUCCESS
    CONF_RECEIVED,        ///< DPP-CONF-RECEIVED
    FAILED                ///< DPP-CONF-FAILED or any other DPP-FAIL
};

/** @brief Payload of sta_wlan_hal::Event::Dpp_Enrollee_Event. */
struct sEnrolleeEvent {
    eEnrolleeEvent type = eEnrolleeEvent::NONE; ///< Kind of progress.
    uint32_t freq       = 0; ///< CHIRP_TX: MHz from DPP-TX freq=, 0 when absent or malformed.
};

/**
 * @brief Classify one EndPoint wpaCtrlEvents line, e.g. "<3>DPP-RX src=.. freq=2437 type=0".
 *
 * The "<N>" level prefix is optional. DPP-RX lines with an "ignore=" token are NONE.
 * DPP-TX is CHIRP_TX only for type=13; other transmitted frames are NONE. For CHIRP_TX,
 * *freq_mhz (when given) is the freq= value in MHz, 0 when absent or malformed; it is 0 for
 * every other result.
 * DPP-FAIL is FAILED unless the supplicant only dropped a received frame: "... - ignore message"
 * (an Auth Request for another bootstrapping key or PKEX peer) is AUTH_REQUEST_IGNORED and
 * "... - ignore new one" (an Auth Request during a running exchange, which goes on) is NONE.
 *
 * @param[in] line Event line.
 * @param[out] freq_mhz Optional; the CHIRP_TX frequency in MHz, 0 otherwise.
 * @return The progress type; NONE when the line is not Enrollee progress.
 */
eEnrolleeEvent parse_enrollee_event(const std::string &line, uint32_t *freq_mhz = nullptr);

/**
 * @brief Bus access used by the logic below. WHM implements it over Ambiorix; tests use a mock.
 *
 * It never writes DPP Enable or Role: those are owned by the operator, not the Agent.
 */
class EndpointDppBus {
public:
    /** @brief Virtual destructor. */
    virtual ~EndpointDppBus() {}

    /**
     * @brief Read the operator DPP intent of the EndPoint.
     *
     * @param[out] enable DPP Enable.
     * @param[out] role DPP Role.
     * @return True when both were read.
     */
    virtual bool read_dpp_intent(bool &enable, std::string &role) = 0;

    /**
     * @brief Call GenerateBootstrapURI and read the bootstrap ID it registered.
     *
     * GenerateBootstrapURI returns a GeneratedURI instance index; the ID is the wpa_supplicant
     * bootstrap ID read from that row.
     *
     * @param[in] curve Key curve, e.g. "P-256".
     * @param[in] chan_list URI channel list, empty for none.
     * @param[in] key_hex Private key. Never logged.
     * @param[out] id Bootstrap ID, 0 on failure.
     * @return True when the call succeeded and the ID was read.
     */
    virtual bool call_bootstrap_gen(const std::string &curve, const std::string &chan_list,
                                    const std::string &key_hex, uint32_t &id) = 0;

    /**
     * @brief Read every GeneratedURI row.
     *
     * @param[out] entries The rows.
     * @return True when every row was read.
     */
    virtual bool read_generated_uri(std::vector<sGeneratedUri> &entries) = 0;
};

/**
 * @brief Validate a previously registered ID against GeneratedURI. Never generates an entry.
 *
 * pWHM resets every GeneratedURI ID to 0 when it starts wpa_supplicant and blocks DPP calls
 * until that is done, so the row with our URI still holding our ID means the entry is
 * still in the running supplicant. A read failure or ambiguous rows are UNAVAILABLE.
 *
 * @param[in] bus EndPoint DPP access.
 * @param[in] id Registered bootstrap ID.
 * @param[in] uri Registered URI.
 * @param[out] reason Why the result is not VALID, empty otherwise.
 * @return The validation result.
 */
eBootstrapValidation validate_bootstrap(EndpointDppBus &bus, uint32_t id, const std::string &uri,
                                        std::string &reason);

/**
 * @brief Register the enrollee private key (curve P-256) with pWHM GenerateBootstrapURI.
 *
 * chan_list is the URI channel list in wpa_supplicant "chan=" form ("115/36,40,124/149");
 * pass an empty string for no list (the URI then has no C: field).
 * The bus gives the bootstrap ID only. The URI is read from GeneratedURI after the call,
 * from the row whose ID matches (pWHM reuses the row that already has the same URI).
 * Fails on: empty key, call error, ID 0, GeneratedURI read error, no row with the ID,
 * rows with the ID but different URIs, or an empty or non "DPP:" URI.
 *
 * @param[in] bus EndPoint DPP access.
 * @param[in] private_key_hex Enrollee private key. Never logged.
 * @param[in] chan_list URI channel list, empty for none.
 * @param[out] result ID and URI on success, error on failure.
 * @return True on success.
 */
bool register_bootstrap(EndpointDppBus &bus, const std::string &private_key_hex,
                        const std::string &chan_list, sBootstrapResult &result);

/** @brief One EndPoint Profile instance; path identifies it across reads. */
struct sProfileEntry {
    std::string path;    ///< Instance object path.
    bool enable = false; ///< Profile Enable.
    std::string ssid;    ///< Profile SSID.
};

/**
 * @brief EndPoint Profile table access.
 *
 * WHM enumerates Profile.*. over Ambiorix; tests use a mock.
 */
class ProfileTableBus {
public:
    /** @brief Virtual destructor. */
    virtual ~ProfileTableBus() {}

    /**
     * @brief Read every Profile instance.
     *
     * @param[out] entries The instances; empty when there is none.
     * @return False when the table or one of its rows is unreadable.
     */
    virtual bool read_profiles(std::vector<sProfileEntry> &entries) = 0;
};

/**
 * @brief Check whether the EndPoint has an enabled Profile with an SSID.
 *
 * pWHM has no ProfileNumberOfEntries, so the table is enumerated: an empty table is success
 * with configured=false. The table is read twice to detect a concurrent change (including
 * empty -> populated). Returns false, with configured=false, when either read fails or the
 * instances differ between the two reads.
 *
 * @param[in] bus Profile table access.
 * @param[out] configured True when an enabled Profile with an SSID exists.
 * @return True when both reads succeeded and matched.
 */
bool evaluate_profiles(ProfileTableBus &bus, bool &configured);

/**
 * @brief DPP CCE keys of one pWHM scan entry.
 *
 * has_* is false when the key is missing or unreadable.
 */
struct sCceScanKeys {
    bool has_cce        = false; ///< DPPCCE was read.
    bool cce            = false; ///< DPPCCE
    bool has_cce_known  = false; ///< DPPCCEKnown was read.
    bool cce_known      = false; ///< DPPCCEKnown
    bool has_seen       = false; ///< SeenMsAgo was read.
    int64_t seen_ms_ago = -1;    ///< SeenMsAgo, -1 unknown
};

/**
 * @brief Fill the CCE fields of a scan entry.
 *
 * The entry is known only when DPPCCEKnown is true and
 * DPPCCE is readable; present only when known and DPPCCE is true. A missing or negative age is
 * -1; a larger age than int32_t holds is clamped.
 *
 * @param[in] keys CCE keys read from pWHM.
 * @param[in,out] entry Scan entry whose CCE fields are set.
 */
void apply_cce_scan_keys(const sCceScanKeys &keys, sScanResult &entry);

/** @brief pWHM startScan reason of watcher scans, counted in ScanStats.ScanReason. */
const char *const kCceScanReason = "DppCceWatch";

/** @brief Outcome of one watcher scan request. Only STARTED called startScan successfully. */
enum class eCceScanRequest {
    STARTED,           ///< startScan succeeded.
    HAL_SCAN_ACTIVE,   ///< The HAL's own scan runs; the bus was not touched.
    PWHM_SCAN_ACTIVE,  ///< pWHM ScanResults.ScanInProgress is true.
    READINESS_UNKNOWN, ///< ScanInProgress unreadable.
    START_FAILED       ///< startScan call failed.
};

/**
 * @brief Name of a watcher scan request outcome, for logs.
 *
 * @param[in] result Outcome.
 * @return Static name string.
 */
const char *cce_scan_request_name(eCceScanRequest result);

/** @brief Radio scan access for the watcher. WHM implements it over Ambiorix; tests use a mock. */
class CceScanBus {
public:
    /** @brief Virtual destructor. */
    virtual ~CceScanBus() {}

    /**
     * @brief Read pWHM ScanResults.ScanInProgress of the radio.
     *
     * @param[out] in_progress True while a scan runs.
     * @return True when the value was read.
     */
    virtual bool read_scan_in_progress(bool &in_progress) = 0;

    /**
     * @brief Call startScan on the radio.
     *
     * @param[in] reason Scan reason, counted in ScanStats.ScanReason.
     * @return True when the call succeeded.
     */
    virtual bool start_scan(const std::string &reason) = 0;
};

/**
 * @brief Non-preempting watcher scan request.
 *
 * Refuses while the HAL's own scan is active (no bus
 * access) or pWHM reports a scan in progress or cannot tell; a refusal starts nothing. Never
 * stops a scan (the bus has no stop) and does not track the scan it starts.
 *
 * @param[in] bus Radio scan access.
 * @param[in] hal_scan_active True while the HAL's own scan runs.
 * @return STARTED, or why no scan was started.
 */
eCceScanRequest request_cce_scan(CceScanBus &bus, bool hal_scan_active);

/** @brief End of a radio scan as seen by the watcher. */
enum class eCceScanComplete {
    NONE,  ///< No watcher scan pending, or not a final result: nothing to report.
    DONE,  ///< The watcher scan finished; its results are readable.
    FAILED ///< The watcher scan ended with an error.
};

/**
 * @brief Classify the end of a radio scan for the watcher.
 *
 * Classify a radio ScanComplete Result ("done" or "error") while a watcher scan started by
 * request_cce_scan() may be running. Any other result, or no pending watcher scan, is NONE.
 *
 * @param[in] cce_scan_pending True while a watcher scan started by request_cce_scan() runs.
 * @param[in] result ScanComplete Result value.
 * @return DONE, FAILED or NONE.
 */
eCceScanComplete cce_scan_complete(bool cce_scan_pending, const std::string &result);

/** @brief Payload of sta_wlan_hal::Event::Dpp_Cce_Scan_Done. */
struct sCceScanDone {
    bool ok = false; ///< false: the scan ended with an error.
};

} // namespace sta_dpp
} // namespace bwl

#endif // _BWL_STA_DPP_ENROLLEE_H_
