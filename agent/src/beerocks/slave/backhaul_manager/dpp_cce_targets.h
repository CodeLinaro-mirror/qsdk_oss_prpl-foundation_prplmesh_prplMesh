/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _DPP_CCE_TARGETS_H_
#define _DPP_CCE_TARGETS_H_

#include "dpp_enrollee_channel_pair.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

/*
 * CCE-targeted chirp: pure decisions, no I/O. The
 * Agent state machine feeds scan reads and pass results in and acts on the output.
 * - Watch cadence: fast scan rounds for a window after READY or an event, else slow.
 * - Fallback timer: first URI-channel pass a fixed time after READY, then at the retry
 *   cooldown steps; independent of the watch cadence.
 * - CCE target: one target per bSTA band, rebuilt from each scan read (no stored
 *   BSSID table); a failed target backs off; a rising edge retries at once.
 * - Scope: URI frequencies for the fallback freq_list, and the frequencies a scoped
 *   pass may send DPP-TX on.
 */

namespace beerocks {
namespace dpp_enrollee {

/**
 * @brief Get the center frequency of a 20 MHz channel.
 *
 * @param[in] channel Channel number.
 * @param[in] band Band of the channel (5.8 GHz counts as 5 GHz).
 * @return Center frequency in MHz, or 0 when the channel is not in band.
 */
uint32_t channel_to_freq(uint8_t channel, eFreqType band);

/**
 * @brief Format frequencies in the SET freq_list form.
 *
 * @param[in] freqs Frequencies in MHz.
 * @return Frequencies separated by single spaces ("5180 5745"), or "" when freqs is empty.
 */
std::string freqs_string(const std::vector<uint32_t> &freqs);

/** @brief When the watch runs fast scan rounds. */
struct sWatchCadence {
    std::chrono::steady_clock::time_point fast_until{}; ///< End of the fast window.
};

/**
 * @brief Run fast watch rounds until at least now + window.
 *
 * Called on READY, a rising edge, a failed target cycle and a fallback pass end. Never
 * shortens a running fast window.
 *
 * @param[in,out] cadence Watch cadence.
 * @param[in] now Current time.
 * @param[in] window Length of the fast window.
 */
void watch_cadence_boost(sWatchCadence &cadence, std::chrono::steady_clock::time_point now,
                         std::chrono::seconds window);

/**
 * @brief Get the interval to the next watch round.
 *
 * @param[in] cadence Watch cadence.
 * @param[in] now Start time of the current round.
 * @param[in] fast Interval inside the fast window.
 * @param[in] slow Interval outside the fast window.
 * @return fast when now is inside the fast window, slow otherwise.
 */
std::chrono::seconds watch_interval(const sWatchCadence &cadence,
                                    std::chrono::steady_clock::time_point now,
                                    std::chrono::seconds fast, std::chrono::seconds slow);

/**
 * @brief Get the time from a watch round to the next one, which reads the scans of this round.
 *
 * A round that started a scan while none was pending from the previous round reads it after
 * first_read (the scan time) instead of a full interval, so the first CCE read after READY or
 * after a round without a scan does not wait one round.
 *
 * @param[in] scan_pending A scan of the previous round was still pending.
 * @param[in] scan_started This round started a scan.
 * @param[in] interval Normal interval between rounds.
 * @param[in] first_read Time a scan takes.
 * @return first_read when this round started the first scan, interval otherwise.
 */
std::chrono::seconds watch_next_read(bool scan_pending, bool scan_started,
                                     std::chrono::seconds interval,
                                     std::chrono::seconds first_read);

/** @brief CCE scans one watch round started, by bSTA interface, and the ones that ended. */
struct sWatchScanRound {
    std::set<std::string> requested; ///< bSTAs the round requested a CCE scan on.
    std::set<std::string> done;      ///< bSTAs whose CCE scan ended.
};

/**
 * @brief Record that the CCE scan of a bSTA ended (done or failed).
 *
 * @param[in,out] round Scans of the watch round.
 * @param[in] iface bSTA interface name.
 * @return true only for the call that ends the last scan the round requested: the round can
 * read the results at once instead of waiting for its next read. false for an iface the
 * round did not request, a repeated end, or while other scans are pending.
 */
bool watch_scan_done(sWatchScanRound &round, const std::string &iface);

/**
 * @brief A radio WATCH knows: a chirp candidate, or a bSTA still settling after its HAL attach.
 */
struct sWatchRadio {
    std::string iface;      ///< bSTA interface name.
    bool settling  = false; ///< Not a chirp candidate yet: never read.
    bool scan_read = false; ///< Read after a CCE scan WATCH requested on it.
};

/**
 * @brief List the radios without a CCE scan read, for logs.
 *
 * @param[in] radios Radios WATCH knows.
 * @return Interface names, comma separated in order ("wlan1,wlan0"), or "" when none.
 */
std::string watch_unread(const std::vector<sWatchRadio> &radios);

/** @brief Result of watch_decide(). */
enum class eWatchDecide {
    DECIDE, ///< Start the target cycle with what is known.
    WAIT    ///< Wait for the CCE scan reads of the other radios.
};

/**
 * @brief Decide whether a ready CCE target can start its cycle now.
 *
 * A ready CCE target starts its cycle only once every radio has a CCE scan read, so the band
 * order compares all radios.
 *
 * @param[in] radios Radios WATCH knows.
 * @param[in] now Current time.
 * @param[in] decide_by Latest time to decide.
 * @return WAIT while a radio is unread and now < decide_by, DECIDE otherwise (also when there
 * is no radio).
 */
eWatchDecide watch_decide(const std::vector<sWatchRadio> &radios,
                          std::chrono::steady_clock::time_point now,
                          std::chrono::steady_clock::time_point decide_by);

/** @brief URI-channel fallback timer. */
struct sFallbackTimer {
    bool armed = false;                          ///< Armed at bootstrap READY.
    std::chrono::steady_clock::time_point due{}; ///< Time of the next fallback pass.
    size_t failed = 0;                           ///< Fallback passes that ended without onboarding.
};

/**
 * @brief Arm the fallback timer at bootstrap READY and reset the failed pass count.
 *
 * @param[out] timer Fallback timer.
 * @param[in] ready Time of bootstrap READY.
 * @param[in] first Delay of the first fallback pass after ready.
 */
void fallback_timer_arm(sFallbackTimer &timer, std::chrono::steady_clock::time_point ready,
                        std::chrono::seconds first);

/**
 * @brief Record a fallback pass that ended without onboarding.
 *
 * The next pass is due at now + steps[failed] (the last step repeats) + jitter, and the failed
 * count increases.
 *
 * @param[in,out] timer Fallback timer.
 * @param[in] now End of the pass.
 * @param[in] steps Retry cooldown steps in seconds.
 * @param[in] jitter Caller's random 0..max value (never negative), so tests stay deterministic.
 */
void fallback_timer_pass_failed(sFallbackTimer &timer, std::chrono::steady_clock::time_point now,
                                const std::vector<int> &steps, std::chrono::seconds jitter);

/**
 * @brief Check whether a fallback pass is due.
 *
 * @param[in] timer Fallback timer.
 * @param[in] now Current time.
 * @return true when the timer is armed and due at now, false otherwise.
 */
bool fallback_timer_due(const sFallbackTimer &timer, std::chrono::steady_clock::time_point now);

/** @brief State of the CCE target of one bSTA band, kept between scan reads. */
struct sCceTargetState {
    bool baseline = false;          ///< A read was taken; the first one never counts as rising.
    std::set<uint32_t> fresh_freqs; ///< Fresh safe CCE frequencies of the last read.
    size_t backoff_step = 0;        ///< Failed target cycles since the last rising edge.
    std::chrono::steady_clock::time_point next_allowed{}; ///< No target pass before this.
};

/** @brief Why a CCE target is (or is not) set. */
enum class eCceTargetReason {
    NONE,  ///< No fresh safe CCE on the band.
    FRESH, ///< Fresh safe CCE, no new frequency (includes the first read).
    RISING ///< A fresh safe CCE frequency that the previous read did not have.
};

/**
 * @brief Get the name of a CCE target reason, for logs.
 *
 * @param[in] reason CCE target reason.
 * @return Name of the reason.
 */
const char *to_string(eCceTargetReason reason);

/** @brief The CCE target of one bSTA band after a scan read. */
struct sCceTarget {
    eCceTargetReason reason = eCceTargetReason::NONE; ///< Why the band is a CCE target.
    bool ready              = false; ///< reason is not NONE and the backoff has passed.
    std::vector<uint32_t> freqs;     ///< Fresh safe CCE frequencies, ascending, at most max_freqs.
    size_t dropped = 0;              ///< Fresh safe frequencies left out by the cap.
    size_t bssids  = 0;              ///< Fresh CCE entries on safe channels.
    size_t unsafe  = 0;              ///< CCE entries on unsafe channels: never in freqs.
    std::chrono::steady_clock::time_point next_allowed{}; ///< Backoff end when not ready.
    /// Strongest RSSI (dBm) of the counted (fresh safe) entries; only when rssi_known.
    int8_t best_rssi = 0;
    bool rssi_known  = false; ///< best_rssi holds a level.
};

/**
 * @brief Rebuild the CCE target of one bSTA band from one scan read.
 *
 * An entry counts when its CCE is known and present. Safe channels follow
 * chirp_channel_safe() (DFS, unlisted or other band: unsafe, counted only). A safe entry seen
 * at most freshness ago (known age) adds its frequency. Over max_freqs, the youngest
 * frequencies are kept. A frequency that the previous read did not have is a rising edge (not
 * on the first read): it clears the backoff.
 *
 * @param[in,out] state Target state of the band, kept between reads.
 * @param[in] entries Scan entries of the read.
 * @param[in] band Band of the bSTA.
 * @param[in] channels Channels of the radio with their DFS state.
 * @param[in] now Time of the read.
 * @param[in] freshness Maximum age of a counted entry.
 * @param[in] max_freqs Maximum number of target frequencies.
 * @return The CCE target of the band.
 */
sCceTarget cce_target_update(sCceTargetState &state, const std::vector<sCceScanEntry> &entries,
                             eFreqType band, const ChannelDfsMap &channels,
                             std::chrono::steady_clock::time_point now,
                             std::chrono::seconds freshness, size_t max_freqs);

/**
 * @brief Record a target cycle that ended without onboarding.
 *
 * No target pass before now + steps[backoff_step] (the last step repeats,
 * 120 -> 240 -> 480 s); the step increases.
 *
 * @param[in,out] state Target state of the band.
 * @param[in] now End of the cycle.
 * @param[in] steps Backoff steps in seconds.
 */
void cce_target_failed(sCceTargetState &state, std::chrono::steady_clock::time_point now,
                       const std::vector<int> &steps);

/**
 * @brief Check whether a bwl scan RSSI holds a level.
 *
 * @param[in] rssi Scan RSSI in dBm.
 * @return true for a negative dBm level, false for the UINT8_MAX "unknown" marker.
 */
bool scan_rssi_known(int8_t rssi);

/**
 * @brief Rank the ready targets of a WATCH round.
 *
 * More fresh CCE BSSIDs first; then a known RSSI before an unknown one, the stronger first;
 * then the band order. Targets that are not ready are left out.
 *
 * @param[in] targets Targets in candidate band order.
 * @return Indices into targets of the ready targets, ranked.
 */
std::vector<size_t> cce_target_order(const std::vector<sCceTarget> &targets);

} // namespace dpp_enrollee
} // namespace beerocks

#endif // _DPP_CCE_TARGETS_H_
