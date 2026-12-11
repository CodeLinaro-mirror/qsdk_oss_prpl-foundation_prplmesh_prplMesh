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

/** @brief Bootstrap ID owned by the Agent on one bSTA, with its validation and retry times. */
struct DppBootstrapCache : bwl::sta_dpp::sBootstrapRegistration {
    std::chrono::steady_clock::time_point retry_after{};   ///< No registration before this time.
    std::chrono::steady_clock::time_point next_validate{}; ///< Next validation of the ID.
};

/** @brief A bSTA with an operational HAL, as the campaign sees it. */
struct sChirpBsta {
    std::string iface; ///< bSTA interface name.
    /// HAL attachment generation; 0 = not attached yet.
    uint64_t generation = 0;
    /// No DPP chirp before this time (HAL attach + DPP_CHIRP_EP_SETTLE_SECONDS).
    std::chrono::steady_clock::time_point not_before{};
};

/** @brief Result of DppChirpHost::chirp_stop(). */
enum class eChirpStopResult {
    NO_HAL, ///< The bSTA has no HAL.
    OK,     ///< The chirp was stopped.
    FAILED  ///< The stop request failed.
};

/**
 * @brief Interface of the Agent for the chirp campaign.
 *
 * What the chirp campaign needs from the Agent. The Backhaul Manager implements it on its bSTA
 * HALs and the AgentDB; unit tests fake it. Every bSTA call takes the bSTA interface name.
 */
class DppChirpHost {
public:
    virtual ~DppChirpHost() = default;
    /**
     * @brief Check whether the Agent may chirp.
     *
     * @return True for a wireless Agent that is not the gateway and not in reset.
     */
    virtual bool chirp_allowed() const = 0;
    /**
     * @brief Check whether the Agent is an unconfigured Enrollee.
     *
     * @return True when every bSTA is operational and has no enabled profile.
     */
    virtual bool agent_unconfigured() const = 0;
    /**
     * @brief Get the bSTAs with an operational HAL.
     *
     * @return The bSTAs, in radio order.
     */
    virtual std::vector<sChirpBsta> chirp_bstas() const = 0;
    /**
     * @brief Get the band and channels of the radio of a bSTA.
     *
     * @param[in] sta_iface bSTA interface name.
     * @param[out] band Band of the radio.
     * @param[out] channels Channels of the radio with their DFS state.
     * @return False when the radio is unknown.
     */
    virtual bool chirp_radio(const std::string &sta_iface, beerocks::eFreqType &band,
                             ChannelDfsMap &channels) const = 0;
    /**
     * @brief Get the preferred backhaul band of the device configuration.
     *
     * @return The preferred band.
     */
    virtual beerocks::eFreqType preferred_band() const = 0;
    /**
     * @brief Get the main bootstrap of a bSTA (URI channel list).
     *
     * @param[in] sta_iface bSTA interface name.
     * @return The main bootstrap, nullptr when none.
     */
    virtual const DppBootstrapCache *main_bootstrap(const std::string &sta_iface) const = 0;
    /**
     * @brief Start a chirp.
     *
     * @param[in] sta_iface bSTA interface name.
     * @param[in] id Bootstrap ID to chirp.
     * @return False when refused or without HAL.
     */
    virtual bool chirp_start(const std::string &sta_iface, uint32_t id) = 0;
    /**
     * @brief Stop the chirp of a bSTA (DPP StopActiveChirp).
     *
     * @param[in] sta_iface bSTA interface name.
     * @return Result of the stop.
     */
    virtual eChirpStopResult chirp_stop(const std::string &sta_iface) = 0;
    /**
     * @brief Request a CCE scan.
     *
     * @param[in] sta_iface bSTA interface name.
     * @return True when the scan started.
     */
    virtual bool request_cce_scan(const std::string &sta_iface) = 0;
    /**
     * @brief Read the scan results the supplicant already holds; starts no scan.
     *
     * @param[in] sta_iface bSTA interface name.
     * @param[out] results Scan results.
     */
    virtual void read_scan_results(const std::string &sta_iface,
                                   std::vector<bwl::sScanResult> &results) = 0;
    /**
     * @brief Check that the supplicant still has a bootstrap ID.
     *
     * @param[in] sta_iface bSTA interface name.
     * @param[in] id Bootstrap ID.
     * @param[in] uri URI the ID was registered with.
     * @param[out] reason Why the ID is not valid.
     * @return Validation result.
     */
    virtual bwl::sta_dpp::eBootstrapValidation validate_bootstrap(const std::string &sta_iface,
                                                                  uint32_t id,
                                                                  const std::string &uri,
                                                                  std::string &reason) = 0;
    /**
     * @brief Register a bootstrap of a key with a URI channel list.
     *
     * @param[in] sta_iface bSTA interface name.
     * @param[in] key_hex Private key (hex).
     * @param[in] chan_list URI channel list in "chan=" form.
     * @param[out] result Registered bootstrap ID and URI.
     * @return True when registered.
     */
    virtual bool bootstrap_gen(const std::string &sta_iface, const std::string &key_hex,
                               const std::string &chan_list,
                               bwl::sta_dpp::sBootstrapResult &result) = 0;
};

/**
 * @brief Bounded first-boot DPP chirp campaign of the Agent.
 *
 * Bounded first-boot DPP chirp campaign of the Agent: one per Agent process, kept in memory
 * (survives RESTART). WATCH first: a ready CCE target or a due fallback starts one cycle of
 * passes, and every cycle ends back in WATCH. Any backhaul connection ends it (DONE).
 */
class DppEnrolleeChirpCampaign {
public:
    /** @brief Clock of the campaign. */
    using Clock = std::chrono::steady_clock;

    /** @brief State of the campaign. */
    enum class eDppChirpState {
        IDLE,     ///< Not started.
        PASS,     ///< A chirp pass runs.
        PAUSE,    ///< Gap between two passes.
        EXCHANGE, ///< A DPP exchange after an answered chirp runs.
        WATCH,    ///< CCE watch between cycles.
        DONE      ///< A backhaul connected: the campaign ended.
    };

    /** @brief Campaign state. */
    struct sDppChirpCampaign {
        eDppChirpState state = eDppChirpState::IDLE; ///< Campaign state.
        std::string iface;                           ///< bSTA of the running pass or exchange
        int passes = 0;                              ///< completed passes in the current cycle
        /// The running cycle (the existing chirp): a fallback on the URI channels
        /// (trigger=schedule) or a CCE target cycle on the bSTAs of targets (trigger=cce).
        bool fallback_cycle = false;
        /// Target bSTAs in rank order, each with its CCE frequencies (the URI list of its
        /// passes). Empty in a fallback cycle.
        std::vector<sChirpCycleTarget> targets;
        /// Target cycles started after an answered last pass since the last WATCH start.
        unsigned answered_restarts = 0;
        sWatchCadence cadence;   ///< fast watch rounds until fast_until
        sFallbackTimer fallback; ///< armed at the first eligible bSTA
        int chirps = 0;          ///< chirps sent (DPP-TX type=13) in the running pass
        /// EC 6.2.3 iteration over the bSTAs: picks the bSTA, enforces the pause.
        sChirpIteration iteration;
        /// bSTAs of the running cycle at the last pass start (its target bSTAs in rank order,
        /// or every candidate in a fallback cycle): the pass budget of the cycle.
        std::vector<std::string> cycle_ifaces;
        /// bSTAs of the current iteration at the last pass start, chirp order: one target bSTA
        /// in a CCE target cycle (primary first), every candidate in a fallback cycle.
        std::vector<std::string> iteration_ifaces;
        int start_failures = 0; ///< Refused chirp starts in a row.
        /// Answered or stopped bSTA: chirps first once the iteration allows it.
        std::string retry_iface;
        Clock::time_point deadline{}; ///< Next action: pass guard, gap or exchange end, next round.
        Clock::time_point pass_start{}; ///< Start of the running pass.
        /// Pass end the running pass must keep the EC 6.2.3 pause after, checked at its first
        /// chirp; {} for a pass after a band switch or the first pass (nothing to check).
        Clock::time_point pause_from{};
        /// Per bSTA: how much before the pause end a pass may start (supplicant scan time before
        /// the first chirp, less a margin). Kept for the Agent lifetime, only lowered.
        ChirpScanLeads scan_leads;
        /// End of the WAIT_WPS hold in PAUSE: set for the pause between two passes of a cycle,
        /// cleared in WATCH.
        Clock::time_point hold_until{};
        /// The last WATCH round requested a CCE scan on at least one bSTA: WATCH holds the
        /// WAIT_WPS restart, which would drop the bSTA and its scan results, until the next round.
        bool watch_scanning = false;
        /// CCE scans the last WATCH round started. When all of them have ended, the round
        /// results are read at once (early read) instead of at the next round.
        sWatchScanRound watch_scans;
        /// Deadline of the next regular WATCH round. An early read keeps it, so the scan
        /// cadence does not change.
        Clock::time_point watch_next_round{};
        bool watch_early_read = false; ///< The round scans ended: read them at once.
        /// Per bSTA, the HAL attachment generation of its last CCE scan read that WATCH
        /// requested; a reattach makes the read stale.
        std::map<std::string, uint64_t> watch_scan_read;
        /// A ready CCE target waits for unread radios until this time; {} = no wait running.
        Clock::time_point decide_by{};
        /// DPP-CONF-RECEIVED seen in the running exchange.
        bool conf_received = false;
        /// Set when a received configuration never led to Connected: WAIT_WPS restarts the bSTA.
        bool restart_bsta = false;
        /// Auth Request seen (DPP-RX type=0), no AUTH-SUCCESS yet. wpa_supplicant reports it
        /// before its own key check: the campaign is kept here and restored when the request
        /// is dropped as not for this Enrollee (AUTH_REQUEST_IGNORED).
        bool auth_pending              = false;
        eDppChirpState auth_prev_state = eDppChirpState::IDLE; ///< State before the Auth Request.
        std::string auth_prev_iface;                           ///< bSTA before the Auth Request.
        Clock::time_point auth_prev_deadline{}; ///< Deadline before the Auth Request.
    };

    /**
     * @brief Create the campaign.
     *
     * @param[in] host Agent side: eligibility, bSTAs and their HAL calls. Must outlive the
     *                 campaign.
     * @param[in] key_store Key of the CCE bootstraps. Must outlive the campaign.
     * @param[in] now Clock; tests inject their own.
     */
    DppEnrolleeChirpCampaign(DppChirpHost &host, const DppEnrolleeKeyStore &key_store,
                             std::function<Clock::time_point()> now = Clock::now);

    /**
     * @brief Start or advance the campaign. Called in WAIT_WPS only.
     */
    void run();
    /**
     * @brief Check whether the campaign holds the expired WAIT_WPS timeout.
     *
     * True while the campaign defers the expired WAIT_WPS timeout: during a chirp pass, the
     * pause before the next pass of the cycle and a WATCH round that requested a CCE scan (all
     * three only while the Agent is an unconfigured Enrollee) and during a chirp-triggered
     * exchange. Never for more than DPP_CHIRP_HOLD_MAX_SECONDS after expired_at.
     *
     * @param[in] expired_at Time the WAIT_WPS timeout expired (state_time_stamp_timeout).
     * @return True while the campaign holds the timeout.
     */
    bool holds_wait_wps(Clock::time_point expired_at);
    /**
     * @brief Stop the chirp the campaign owns (see owned_iface()) through the HAL of its bSTA.
     *
     * Call it before that HAL is reset or when the DPP intent ends.
     * Best effort and idempotent: without an owned chirp nothing is sent. No pass is counted;
     * the stopped bSTA counts for the EC 6.2.3 pause and chirps first again once allowed.
     * Events of the stopped pass are ignored because no pass runs.
     *
     * @param[in] reason Logged.
     */
    void stop_owned(const char *reason);
    /**
     * @brief Get the bSTA whose supplicant chirp the campaign owns.
     *
     * @return The bSTA, "" when none.
     */
    std::string owned_iface() const;
    /**
     * @brief Apply a DPP Enrollee event of iface to the campaign.
     *
     * Only the bSTA of the running pass or exchange changes it.
     *
     * @param[in] iface bSTA interface name.
     * @param[in] type Event type.
     * @param[in] freq DPP-TX frequency in MHz, 0 when absent.
     */
    void handle_enrollee_event(const std::string &iface, bwl::sta_dpp::eEnrolleeEvent type,
                               uint32_t freq);
    /**
     * @brief Handle the end of the CCE scan of a bSTA.
     *
     * @param[in] iface bSTA interface name.
     * @param[in] ok False on a scan error.
     */
    void handle_cce_scan_done(const std::string &iface, bool ok);
    /**
     * @brief End the campaign for this process on any backhaul connection.
     *
     * @param[in] iface bSTA interface name of the connection.
     */
    void backhaul_connected(const std::string &iface);
    /**
     * @brief Take the bSTA restart request.
     *
     * @return True once after a received configuration never led to Connected: restart the bSTA.
     */
    bool take_restart_bsta();

    /**
     * @brief Get the campaign state, read only (logs and unit tests).
     *
     * @return The campaign state.
     */
    const sDppChirpCampaign &campaign() const { return m_campaign; }
    /**
     * @brief Get the name of a campaign state, for logs.
     *
     * @param[in] state Campaign state.
     * @return Name of the state.
     */
    static const char *dpp_chirp_state_name(eDppChirpState state);
    /// DPP auto chirp. No data model switch: enabled whenever the bootstrap is READY.
    const bool DPP_AUTO_CHIRP_ENABLED         = true;
    const int DPP_CHIRP_PAUSE_SECONDS         = 30;  ///< after each band iteration (EC 6.2.3)
    const int DPP_CHIRP_BAND_SWITCH_SECONDS   = 2;   ///< between the bands of one iteration
    const int DPP_CHIRP_PASSES_PER_CYCLE      = 4;   ///< Passes per target or fallback cycle.
    const int DPP_CHIRP_PASS_WATCHDOG_SECONDS = 60;  ///< pass start guard (lost DPP-CHIRP-STOPPED)
    const int DPP_CHIRP_SECS_PER_URI_CHANNEL  = 6;   ///< added to the start guard per URI channel
    const int DPP_CHIRP_TX_PROGRESS_SECONDS   = 15;  ///< guard after each chirp sent (DPP-TX)
    const int DPP_CHIRP_PASS_MAX_SECONDS      = 300; ///< Pass guard cap.
    const int DPP_CHIRP_AUTH_WAIT_SECONDS     = 10;  ///< DPP-RX type=0 -> AUTH-SUCCESS
    const int DPP_CHIRP_EXCHANGE_WAIT_SECONDS = 60;  ///< AUTH/CONF -> Connected
    const int DPP_CHIRP_RETRY_SECONDS         = 10;  ///< chirp RPC refused
    const int DPP_CHIRP_RECHECK_SECONDS       = 2;   ///< not eligible yet
    const int DPP_CHIRP_EP_SETTLE_SECONDS     = 20;  ///< HAL attach -> first chirp
    const int DPP_CHIRP_HOLD_GRACE_SECONDS    = 12;  ///< WAIT_WPS hold slack: RETRY + RECHECK
    /// A pass starts up to the scan lead of its bSTA before the pause ends: the supplicant scan
    /// delay before its first chirp, less the margin, at most the max. See dpp_chirp_pause().
    const int DPP_CHIRP_SCAN_LEAD_MARGIN_MS   = 1500;
    const int DPP_CHIRP_SCAN_LEAD_MAX_SECONDS = 10; ///< Maximum scan lead.
    /// WAIT_WPS hold cap after the timeout expired; one cycle holds at most about 1340 s, WATCH
    /// holds round after round until this cap.
    const int DPP_CHIRP_HOLD_MAX_SECONDS = 1800;
    /// Refused chirp starts before the next bSTA in band order gets the pass.
    const int DPP_CHIRP_START_FAILURES_BEFORE_SKIP = 2;
    // CCE watch first: every cycle is a CCE target or a fallback cycle.
    const int DPP_CHIRP_WATCH_INTERVAL_SECONDS      = 60;  ///< fast rounds, one scan per radio
    const int DPP_CHIRP_WATCH_FIRST_READ_SECONDS    = 10;  ///< scan time: first scan read early
    const int DPP_CHIRP_WATCH_SLOW_INTERVAL_SECONDS = 120; ///< outside the fast window
    const int DPP_CHIRP_WATCH_FAST_WINDOW_SECONDS = 600; ///< after READY, a rise or a failed cycle
    const int DPP_CHIRP_CCE_FRESH_SECONDS         = 120; ///< CCE seen at most this long ago
    /// A ready CCE target waits for a CCE scan read of every radio at most one EndPoint settle
    /// plus one first scan read.
    const int DPP_CHIRP_WATCH_DECIDE_MAX_SECONDS =
        DPP_CHIRP_EP_SETTLE_SECONDS + DPP_CHIRP_WATCH_FIRST_READ_SECONDS;
    /// CCE frequencies of a target (each target of a cycle): logged, and the URI list of its
    /// target cycle passes.
    const size_t DPP_CHIRP_TARGET_MAX_FREQS = 8;
    /// Target cycles started right after an answered last pass, per WATCH start.
    const unsigned DPP_CHIRP_ANSWERED_RESTARTS_MAX = 2;
    const int DPP_CHIRP_FALLBACK_FIRST_SECONDS     = 180; ///< READY to the first fallback
    const int DPP_CHIRP_COOLDOWN_JITTER_SECONDS    = 60;  ///< 0..60 s added to a fallback step
    /// Fallback timer after each failed fallback; the last step repeats.
    const std::vector<int> DPP_CHIRP_RETRY_COOLDOWN_SECONDS = {600, 1200, 1800};
    /// Backoff of a CCE target after each failed target cycle; the last step repeats.
    const std::vector<int> DPP_CHIRP_TARGET_BACKOFF_SECONDS = {120, 240, 480};

private:
    /// A bSTA that may chirp now: HAL operational, bootstrap ID registered in the current HAL
    /// attachment and validated, settle time over.
    struct sDppChirpCandidate {
        std::string iface;                            ///< bSTA interface name.
        uint64_t generation                = 0;       ///< HAL attachment generation.
        const DppBootstrapCache *bootstrap = nullptr; ///< Main bootstrap of the bSTA.
        eFreqType band                     = eFreqType::FREQ_UNKNOWN; ///< Band of the radio.
        ChannelDfsMap channels; ///< Channels of the radio with their DFS state.
    };
    /// A bSTA in its EndPoint settle time: not a chirp candidate yet, but a ready CCE target
    /// waits for its CCE scan read.
    struct sDppSettlingRadio {
        std::string iface;            ///< bSTA interface name.
        Clock::time_point not_before; ///< End of the settle time.
    };
    /**
     * @brief End the current chirp pass and schedule the next one (or end the cycle).
     *
     * @param[in] end Why the pass ended; selects the gap before the next pass and is logged.
     * @param[in] stop_supplicant_chirp Send DPP StopActiveChirp to the pass iface first; false
     *        when the supplicant already reported DPP-CHIRP-STOPPED.
     */
    void end_dpp_chirp_pass(eChirpPassEnd end, bool stop_supplicant_chirp);
    /**
     * @brief Check whether a chirp sent by a bSTA is chirp-safe.
     *
     * @param[in] sta_iface bSTA interface name.
     * @param[in] freq Chirp frequency (MHz).
     * @return True when safe; an unknown radio is unsafe.
     */
    bool dpp_chirp_freq_safe(const std::string &sta_iface, uint32_t freq);
    /**
     * @brief Get the EC 6.2.3 pause before the next iteration on ifaces, less their scan lead.
     *
     * @param[in] ifaces bSTA interface names of the next iteration.
     * @return The pause.
     */
    std::chrono::milliseconds dpp_chirp_pause(const std::vector<std::string> &ifaces) const;
    /**
     * @brief End the running cycle.
     *
     * Back off its CCE target or step the fallback timer, boost the watch cadence and return to
     * WATCH at once.
     *
     * @param[in] reason Logged.
     */
    void end_dpp_retry_cycle(const char *reason);
    /**
     * @brief Get the attached bSTAs still in their EndPoint settle time (bootstrap ID not needed).
     *
     * @param[in] now Current time.
     * @return The settling bSTAs.
     */
    std::vector<sDppSettlingRadio> dpp_settling_radios(Clock::time_point now);
    /**
     * @brief Get the chirp candidates.
     *
     * @param[in] now Current time.
     * @return Candidates in chirp order: preferred backhaul band first, then 5, 2.4 and 6 GHz.
     */
    std::vector<sDppChirpCandidate> dpp_chirp_candidates(Clock::time_point now);
    /**
     * @brief Read the scan results of a candidate (starts no scan) and return its CCE target.
     *
     * @param[in] candidate Chirp candidate.
     * @param[in] now Current time.
     * @return The CCE target of the candidate.
     */
    sCceTarget read_dpp_cce_target(const sDppChirpCandidate &candidate, Clock::time_point now);
    /**
     * @brief Check whether a ready CCE target waits for unread radios.
     *
     * A ready CCE target waits until every radio, settling ones included, has a CCE scan read,
     * at most until decide_by.
     *
     * @param[in] candidates Chirp candidates.
     * @param[in] now Current time.
     * @param[out] wake Next useful round; only on wait.
     * @return True on wait.
     */
    bool dpp_watch_target_wait(const std::vector<sDppChirpCandidate> &candidates,
                               Clock::time_point now, Clock::time_point &wake);
    /**
     * @brief Run one WATCH round.
     *
     * A ready CCE target starts a cycle, else a due fallback, else scan.
     *
     * @param[in] candidates Chirp candidates.
     * @param[in] now Current time.
     */
    void run_dpp_watch_round(const std::vector<sDppChirpCandidate> &candidates,
                             Clock::time_point now);
    /**
     * @brief Get the bootstrap ID a pass on candidate chirps with.
     *
     * Bootstrap ID a pass on candidate chirps with. A target cycle on its target bSTA uses a
     * bootstrap of the same key whose URI lists the CCE channels (registered or validated
     * here); any other pass, or any failure, uses the main bootstrap.
     *
     * @param[in] candidate Chirp candidate.
     * @param[in] now Current time.
     * @param[out] chan_list URI channel list of the returned ID.
     * @return The bootstrap ID.
     */
    uint32_t dpp_cycle_bootstrap_id(const sDppChirpCandidate &candidate, Clock::time_point now,
                                    std::string &chan_list);
    /**
     * @brief Get the number of passes of the running cycle.
     *
     * Passes of the running cycle: DPP_CHIRP_PASSES_PER_CYCLE for each target bSTA of the
     * cycle; DPP_CHIRP_PASSES_PER_CYCLE for a fallback cycle.
     *
     * @return Number of passes.
     */
    int dpp_cycle_passes() const;

    DppChirpHost &m_host;                     ///< Agent side of the campaign.
    const DppEnrolleeKeyStore &m_key_store;   ///< Key of the CCE bootstraps.
    std::function<Clock::time_point()> m_now; ///< Clock.
    sDppChirpCampaign m_campaign;             ///< Campaign state.
    /// Same key, CCE channels as URI list: chirped by a target cycle, see dpp_cycle_bootstrap_id().
    /// The BWL has no bootstrap remove call, so a changed list leaves the old ID in pWHM.
    std::map<std::string, DppBootstrapCache> m_dpp_cce_bootstraps;
    /// WAIT_WPS expiry whose deferral was logged; each WAIT_WPS entry arms a new expiry.
    Clock::time_point m_dpp_hold_logged_for{};
    /// WATCH round counters for the round log; kept across RESTART.
    sWatchRoundStats m_dpp_watch_stats;
    /// Chirp-safe channels last logged per sta_iface; the log shows on target which channels
    /// (6 GHz included) the AgentDB map lists as chirp-safe.
    std::map<std::string, std::string> m_dpp_chirp_safe_logged;
    /// Draws the fallback jitter.
    std::mt19937 m_dpp_jitter_rng{std::random_device{}()};
    /** CCE target state per bSTA, updated by each WATCH read. */
    std::map<std::string, sCceTargetState> m_dpp_cce_targets;
};

} // namespace dpp_enrollee
} // namespace beerocks

#endif // _DPP_ENROLLEE_CHIRP_CAMPAIGN_H_