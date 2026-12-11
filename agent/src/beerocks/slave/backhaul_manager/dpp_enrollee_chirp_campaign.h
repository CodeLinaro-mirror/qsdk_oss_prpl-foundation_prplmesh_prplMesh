/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _DPP_ENROLLEE_CHIRP_CAMPAIGN_H_
#define _DPP_ENROLLEE_CHIRP_CAMPAIGN_H_

#include "dpp_cce_targets.h"
#include "dpp_enrollee_channel_pair.h"
#include "dpp_enrollee_keystore.h"

#include <bcl/beerocks_defines.h>
#include <bwl/sta_dpp_enrollee.h>
#include <bwl/sta_wlan_hal_types.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace beerocks {
namespace dpp_enrollee {

/** Bootstrap ID owned by the Agent on one bSTA, with its validation and retry times. */
struct DppBootstrapCache : bwl::sta_dpp::sBootstrapRegistration {
    std::chrono::steady_clock::time_point retry_after{};
    std::chrono::steady_clock::time_point next_validate{};
};

/** A bSTA with an operational HAL, as the campaign sees it. */
struct sChirpBsta {
    std::string iface;
    // HAL attachment generation; 0 = not attached yet.
    uint64_t generation = 0;
    // No DPP chirp before this time (HAL attach + DPP_CHIRP_EP_SETTLE_SECONDS).
    std::chrono::steady_clock::time_point not_before{};
};

/** Result of DppChirpHost::chirp_stop(). */
enum class eChirpStopResult { NO_HAL, OK, FAILED };
/**
 * What the chirp campaign needs from the Agent. The Backhaul Manager implements it on its bSTA
 * HALs and the AgentDB; unit tests fake it. Every bSTA call takes the bSTA interface name.
 */
class DppChirpHost {
public:
    virtual ~DppChirpHost() = default;
    /** A wireless Agent that is not the gateway and not in reset. */
    virtual bool chirp_allowed() const = 0;
    /** Every bSTA is operational and has no enabled profile. */
    virtual bool agent_unconfigured() const = 0;
    /** bSTAs with an operational HAL, in radio order. */
    virtual std::vector<sChirpBsta> chirp_bstas() const = 0;
    /** Band and channels of the radio of sta_iface; false when the radio is unknown. */
    virtual bool chirp_radio(const std::string &sta_iface, beerocks::eFreqType &band,
                             ChannelDfsMap &channels) const = 0;
    /** Preferred backhaul band of the device configuration. */
    virtual beerocks::eFreqType preferred_band() const = 0;
    /** Main bootstrap of sta_iface (URI channel list), nullptr when none. */
    virtual const DppBootstrapCache *main_bootstrap(const std::string &sta_iface) const = 0;
    /** Start a chirp with bootstrap ID id; false when refused or without HAL. */
    virtual bool chirp_start(const std::string &sta_iface, uint32_t id) = 0;
    /** DPP StopChirp. */
    virtual eChirpStopResult chirp_stop(const std::string &sta_iface) = 0;
    /** Request a CCE scan; true when it started. */
    virtual bool request_cce_scan(const std::string &sta_iface) = 0;
    /** Scan results the supplicant already holds; starts no scan. */
    virtual void read_scan_results(const std::string &sta_iface,
                                   std::vector<bwl::sScanResult> &results)             = 0;
    virtual bwl::sta_dpp::eBootstrapValidation validate_bootstrap(const std::string &sta_iface,
                                                                  uint32_t id,
                                                                  const std::string &uri,
                                                                  std::string &reason) = 0;
    virtual bool bootstrap_gen(const std::string &sta_iface, const std::string &key_hex,
                               const std::string &chan_list,
                               bwl::sta_dpp::sBootstrapResult &result)                 = 0;
};

/**
 * Bounded first-boot DPP chirp campaign of the Agent: one per Agent process, kept in memory
 * (survives RESTART). WATCH first: a ready CCE target or a due fallback starts one cycle of
 * passes, and every cycle ends back in WATCH. Any backhaul connection ends it (DONE).
 */
class DppEnrolleeChirpCampaign {
public:
    using Clock = std::chrono::steady_clock;

    enum class eDppChirpState { IDLE, PASS, PAUSE, EXCHANGE, WATCH, DONE };
    struct sDppChirpCampaign {
        eDppChirpState state = eDppChirpState::IDLE;
        std::string iface; // bSTA of the running pass or exchange
        int passes = 0;    // completed passes in the current cycle
        // The running cycle (the existing chirp): a fallback on the URI channels
        // (trigger=schedule) or a CCE target cycle on the bSTAs of targets (trigger=cce).
        bool fallback_cycle = false;
        // Target bSTAs in rank order, each with its CCE frequencies (the URI list of its
        // passes). Empty in a fallback cycle.
        std::vector<sChirpCycleTarget> targets;
        // Target cycles started after an answered last pass since the last WATCH start.
        unsigned answered_restarts = 0;
        sWatchCadence cadence;   // fast watch rounds until fast_until
        sFallbackTimer fallback; // armed at the first eligible bSTA
        int chirps = 0;          // chirps sent (DPP-TX type=13) in the running pass
        // EC 6.2.3 iteration over the bSTAs: picks the bSTA, enforces the pause.
        sChirpIteration iteration;
        // bSTAs of the running cycle at the last pass start (its target bSTAs in rank order,
        // or every candidate in a fallback cycle): the pass budget of the cycle.
        std::vector<std::string> cycle_ifaces;
        // bSTAs of the current iteration at the last pass start, chirp order: one target bSTA
        // in a CCE target cycle (primary first), every candidate in a fallback cycle.
        std::vector<std::string> iteration_ifaces;
        int start_failures = 0;
        // Answered or stopped bSTA: chirps first once the iteration allows it.
        std::string retry_iface;
        Clock::time_point deadline{};
        Clock::time_point pass_start{};
        // Pass end the running pass must keep the EC 6.2.3 pause after, checked at its first
        // chirp; {} for a pass after a band switch or the first pass (nothing to check).
        Clock::time_point pause_from{};
        // Per bSTA: how much before the pause end a pass may start (supplicant scan time before
        // the first chirp, less a margin). Kept for the Agent lifetime, only lowered.
        ChirpScanLeads scan_leads;
        // End of the WAIT_WPS hold in PAUSE: set for the pause between two passes of a cycle,
        // cleared in WATCH.
        Clock::time_point hold_until{};
        // The last WATCH round requested a CCE scan on at least one bSTA: WATCH holds the
        // WAIT_WPS restart, which would drop the bSTA and its scan results, until the next round.
        bool watch_scanning = false;
        // CCE scans the last WATCH round started. When all of them have ended, the round
        // results are read at once (early read) instead of at the next round.
        sWatchScanRound watch_scans;
        // Deadline of the next regular WATCH round. An early read keeps it, so the scan
        // cadence does not change.
        Clock::time_point watch_next_round{};
        bool watch_early_read = false;
        // Per bSTA, the HAL attachment generation of its last CCE scan read that WATCH
        // requested; a reattach makes the read stale.
        std::map<std::string, uint64_t> watch_scan_read;
        // A ready CCE target waits for unread radios until this time; {} = no wait running.
        Clock::time_point decide_by{};
        // DPP-CONF-RECEIVED seen in the running exchange.
        bool conf_received = false;
        // Set when a received configuration never led to Connected: WAIT_WPS restarts the bSTA.
        bool restart_bsta = false;
        // Auth Request seen (DPP-RX type=0), no AUTH-SUCCESS yet. wpa_supplicant reports it
        // before its own key check: the campaign is kept here and restored when the request
        // is dropped as not for this Enrollee (AUTH_REQUEST_IGNORED).
        bool auth_pending              = false;
        eDppChirpState auth_prev_state = eDppChirpState::IDLE;
        std::string auth_prev_iface;
        Clock::time_point auth_prev_deadline{};
    };

    /**
     * @param host Agent side: eligibility, bSTAs and their HAL calls. Must outlive the campaign.
     * @param key_store Key of the CCE bootstraps. Must outlive the campaign.
     * @param now Clock; tests inject their own.
     */
    DppEnrolleeChirpCampaign(DppChirpHost &host, const DppEnrolleeKeyStore &key_store,
                             std::function<Clock::time_point()> now = Clock::now);

    /** Start or advance the campaign. Called in WAIT_WPS only. */
    void run();
    /**
     * True while the campaign defers the expired WAIT_WPS timeout: during a chirp pass, the
     * pause before the next pass of the cycle and a WATCH round that requested a CCE scan (all
     * three only while the Agent is an unconfigured Enrollee) and during a chirp-triggered
     * exchange. Never for more than DPP_CHIRP_HOLD_MAX_SECONDS after expired_at.
     * @param expired_at Time the WAIT_WPS timeout expired (state_time_stamp_timeout).
     */
    bool holds_wait_wps(Clock::time_point expired_at);
    /**
     * @brief Stop the chirp the campaign owns (see owned_iface()) through the HAL of its bSTA.
     * Call it before that HAL is reset or when the DPP intent ends.
     * Best effort and idempotent: without an owned chirp nothing is sent. No pass is counted;
     * the stopped bSTA counts for the EC 6.2.3 pause and chirps first again once allowed.
     * Events of the stopped pass are ignored because no pass runs.
     * @param reason Logged.
     */
    void stop_owned(const char *reason);
    /** bSTA whose supplicant chirp the campaign owns, "" when none. */
    std::string owned_iface() const;
    /**
     * @brief Apply a DPP Enrollee event of iface to the campaign. Only the bSTA of the running
     * pass or exchange changes it; freq is the DPP-TX frequency in MHz, 0 when absent.
     */
    void handle_enrollee_event(const std::string &iface, bwl::sta_dpp::eEnrolleeEvent type,
                               uint32_t freq);
    /** The CCE scan of the bSTA iface ended; ok is false on a scan error. */
    void handle_cce_scan_done(const std::string &iface, bool ok);
    /** Any backhaul connection on iface ends the campaign for this process. */
    void backhaul_connected(const std::string &iface);
    /** True once after a received configuration never led to Connected: restart the bSTA. */
    bool take_restart_bsta();

    /** Campaign state, read only (logs and unit tests). */
    const sDppChirpCampaign &campaign() const { return m_campaign; }
    static const char *dpp_chirp_state_name(eDppChirpState state);
    // DPP auto chirp. No data model switch: enabled whenever the bootstrap is READY.
    const bool DPP_AUTO_CHIRP_ENABLED         = true;
    const int DPP_CHIRP_PAUSE_SECONDS         = 30; // after each band iteration (EC 6.2.3)
    const int DPP_CHIRP_BAND_SWITCH_SECONDS   = 2;  // between the bands of one iteration
    const int DPP_CHIRP_PASSES_PER_CYCLE      = 4;
    const int DPP_CHIRP_PASS_WATCHDOG_SECONDS = 60; // pass start guard (lost DPP-CHIRP-STOPPED)
    const int DPP_CHIRP_SECS_PER_URI_CHANNEL  = 6;  // added to the start guard per URI channel
    const int DPP_CHIRP_TX_PROGRESS_SECONDS   = 15; // guard after each chirp sent (DPP-TX)
    const int DPP_CHIRP_PASS_MAX_SECONDS      = 300;
    const int DPP_CHIRP_AUTH_WAIT_SECONDS     = 10; // DPP-RX type=0 -> AUTH-SUCCESS
    const int DPP_CHIRP_EXCHANGE_WAIT_SECONDS = 60; // AUTH/CONF -> Connected
    const int DPP_CHIRP_RETRY_SECONDS         = 10; // chirp RPC refused
    const int DPP_CHIRP_RECHECK_SECONDS       = 2;  // not eligible yet
    const int DPP_CHIRP_EP_SETTLE_SECONDS     = 20; // HAL attach -> first chirp
    const int DPP_CHIRP_HOLD_GRACE_SECONDS    = 12; // WAIT_WPS hold slack: RETRY + RECHECK
    // A pass starts up to the scan lead of its bSTA before the pause ends: the supplicant scan
    // delay before its first chirp, less the margin, at most the max. See dpp_chirp_pause().
    const int DPP_CHIRP_SCAN_LEAD_MARGIN_MS   = 1500;
    const int DPP_CHIRP_SCAN_LEAD_MAX_SECONDS = 10;
    // WAIT_WPS hold cap after the timeout expired; one cycle holds at most about 1340 s, WATCH
    // holds round after round until this cap.
    const int DPP_CHIRP_HOLD_MAX_SECONDS = 1800;
    // Refused chirp starts before the next bSTA in band order gets the pass.
    const int DPP_CHIRP_START_FAILURES_BEFORE_SKIP = 2;
    // CCE watch first: every cycle is a CCE target or a fallback cycle.
    const int DPP_CHIRP_WATCH_INTERVAL_SECONDS      = 60;  // fast rounds, one scan per radio
    const int DPP_CHIRP_WATCH_FIRST_READ_SECONDS    = 10;  // scan time: first scan read early
    const int DPP_CHIRP_WATCH_SLOW_INTERVAL_SECONDS = 120; // outside the fast window
    const int DPP_CHIRP_WATCH_FAST_WINDOW_SECONDS   = 600; // after READY, a rise or a failed cycle
    const int DPP_CHIRP_CCE_FRESH_SECONDS           = 120; // CCE seen at most this long ago
    // A ready CCE target waits for a CCE scan read of every radio at most one EndPoint settle
    // plus one first scan read.
    const int DPP_CHIRP_WATCH_DECIDE_MAX_SECONDS =
        DPP_CHIRP_EP_SETTLE_SECONDS + DPP_CHIRP_WATCH_FIRST_READ_SECONDS;
    // CCE frequencies of a target (each target of a cycle): logged, and the URI list of its
    // target cycle passes.
    const size_t DPP_CHIRP_TARGET_MAX_FREQS = 8;
    // Target cycles started right after an answered last pass, per WATCH start.
    const unsigned DPP_CHIRP_ANSWERED_RESTARTS_MAX = 2;
    const int DPP_CHIRP_FALLBACK_FIRST_SECONDS     = 180; // READY to the first fallback
    const int DPP_CHIRP_COOLDOWN_JITTER_SECONDS    = 60;  // 0..60 s added to a fallback step
    // Fallback timer after each failed fallback; the last step repeats.
    const std::vector<int> DPP_CHIRP_RETRY_COOLDOWN_SECONDS = {600, 1200, 1800};
    // Backoff of a CCE target after each failed target cycle; the last step repeats.
    const std::vector<int> DPP_CHIRP_TARGET_BACKOFF_SECONDS = {120, 240, 480};

private:
    // A bSTA that may chirp now: HAL operational, bootstrap ID registered in the current HAL
    // attachment and validated, settle time over.
    struct sDppChirpCandidate {
        std::string iface;
        uint64_t generation                = 0;
        const DppBootstrapCache *bootstrap = nullptr;
        eFreqType band                     = eFreqType::FREQ_UNKNOWN;
        ChannelDfsMap channels;
    };
    // A bSTA in its EndPoint settle time: not a chirp candidate yet, but a ready CCE target
    // waits for its CCE scan read.
    struct sDppSettlingRadio {
        std::string iface;
        Clock::time_point not_before;
    };
    /**
     * @brief End the current chirp pass and schedule the next one (or end the cycle).
     * @param end Why the pass ended; selects the gap before the next pass and is logged.
     * @param stop_supplicant_chirp Send DPP StopChirp to the pass iface first; false when the
     *        supplicant already reported DPP-CHIRP-STOPPED.
     */
    void end_dpp_chirp_pass(eChirpPassEnd end, bool stop_supplicant_chirp);
    /** Chirp-safe check of a chirp sent on freq (MHz) by sta_iface; unknown radio is unsafe. */
    bool dpp_chirp_freq_safe(const std::string &sta_iface, uint32_t freq);
    /** EC 6.2.3 pause before the next iteration on ifaces, less their scan lead. */
    std::chrono::milliseconds dpp_chirp_pause(const std::vector<std::string> &ifaces) const;
    /** End the running cycle: back off its CCE target or step the fallback timer,
     *  boost the watch cadence and return to WATCH at once. */
    void end_dpp_retry_cycle(const char *reason);
    /** Attached bSTAs still in their EndPoint settle time (bootstrap ID not needed). */
    std::vector<sDppSettlingRadio> dpp_settling_radios(Clock::time_point now);
    /** Candidates in chirp order: preferred backhaul band first, then 5, 2.4 and 6 GHz. */
    std::vector<sDppChirpCandidate> dpp_chirp_candidates(Clock::time_point now);
    /** Read the scan results of a candidate (starts no scan) and return its CCE target. */
    sCceTarget read_dpp_cce_target(const sDppChirpCandidate &candidate, Clock::time_point now);
    /**
     * A ready CCE target waits until every radio, settling ones included, has a CCE scan read,
     * at most until decide_by. True on wait, with wake set to the next useful round.
     */
    bool dpp_watch_target_wait(const std::vector<sDppChirpCandidate> &candidates,
                               Clock::time_point now, Clock::time_point &wake);
    /** One WATCH round: a ready CCE target starts a cycle, else a due fallback, else scan. */
    void run_dpp_watch_round(const std::vector<sDppChirpCandidate> &candidates,
                             Clock::time_point now);
    /**
     * Bootstrap ID a pass on candidate chirps with. A target cycle on its target bSTA uses a
     * bootstrap of the same key whose URI lists the CCE channels (registered or validated
     * here); any other pass, or any failure, uses the main bootstrap.
     * @param[out] chan_list URI channel list of the returned ID.
     */
    uint32_t dpp_cycle_bootstrap_id(const sDppChirpCandidate &candidate, Clock::time_point now,
                                    std::string &chan_list);
    /**
     * Passes of the running cycle: DPP_CHIRP_PASSES_PER_CYCLE for each target bSTA of the
     * cycle; DPP_CHIRP_PASSES_PER_CYCLE for a fallback cycle.
     */
    int dpp_cycle_passes() const;

    DppChirpHost &m_host;
    const DppEnrolleeKeyStore &m_key_store;
    std::function<Clock::time_point()> m_now;
    sDppChirpCampaign m_campaign;
    // Same key, CCE channels as URI list: chirped by a target cycle, see dpp_cycle_bootstrap_id().
    // The BWL has no bootstrap remove call, so a changed list leaves the old ID in pWHM.
    std::map<std::string, DppBootstrapCache> m_dpp_cce_bootstraps;
    // WAIT_WPS expiry whose deferral was logged; each WAIT_WPS entry arms a new expiry.
    Clock::time_point m_dpp_hold_logged_for{};
    // WATCH round counters for the round log; kept across RESTART.
    sWatchRoundStats m_dpp_watch_stats;
    // Chirp-safe channels last logged per sta_iface; the log shows on target which channels
    // (6 GHz included) the AgentDB map lists as chirp-safe.
    std::map<std::string, std::string> m_dpp_chirp_safe_logged;
    // Draws the fallback jitter.
    std::mt19937 m_dpp_jitter_rng{std::random_device{}()};
    /** CCE target state per bSTA, updated by each WATCH read. */
    std::map<std::string, sCceTargetState> m_dpp_cce_targets;
};

} // namespace dpp_enrollee
} // namespace beerocks

#endif // _DPP_ENROLLEE_CHIRP_CAMPAIGN_H_