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

/** Center frequency (MHz) of 20 MHz channel in band (5.8 GHz counts as 5 GHz); 0 if none. */
uint32_t channel_to_freq(uint8_t channel, eFreqType band);

/** Frequencies separated by single spaces ("5180 5745"), the SET freq_list form; "" if none. */
std::string freqs_string(const std::vector<uint32_t> &freqs);

/** When the watch runs fast scan rounds. */
struct sWatchCadence {
    std::chrono::steady_clock::time_point fast_until{};
};

/** Fast rounds until at least now + window (READY, rising edge, failed target cycle,
 *  fallback pass end). Never shortens a running fast window. */
void watch_cadence_boost(sWatchCadence &cadence, std::chrono::steady_clock::time_point now,
                         std::chrono::seconds window);

/** Interval to the next watch round started at now: fast inside the window, else slow. */
std::chrono::seconds watch_interval(const sWatchCadence &cadence,
                                    std::chrono::steady_clock::time_point now,
                                    std::chrono::seconds fast, std::chrono::seconds slow);

/**
 * Time from a watch round to the next one, which reads the scans of this round. A round
 * that started a scan while none was pending from the previous round reads it after
 * first_read (the scan time) instead of a full interval, so the first CCE read after READY or
 * after a round without a scan does not wait one round.
 */
std::chrono::seconds watch_next_read(bool scan_pending, bool scan_started,
                                     std::chrono::seconds interval,
                                     std::chrono::seconds first_read);

/** CCE scans one watch round started, by bSTA interface, and the ones that ended. */
struct sWatchScanRound {
    std::set<std::string> requested;
    std::set<std::string> done;
};

/**
 * The CCE scan of iface ended (done or failed). True only for the call that ends the last
 * scan the round requested: the round can read the results at once instead of waiting for
 * its next read. An iface the round did not request, or a repeated end, returns false.
 */
bool watch_scan_done(sWatchScanRound &round, const std::string &iface);

/** A radio WATCH knows: a chirp candidate, or a bSTA still settling after its HAL attach. */
struct sWatchRadio {
    std::string iface;
    bool settling  = false; // not a chirp candidate yet: never read
    bool scan_read = false; // read after a CCE scan WATCH requested on it
};

/** Radios without a CCE scan read, comma separated in order ("wlan1,wlan0"); "" if none. */
std::string watch_unread(const std::vector<sWatchRadio> &radios);

enum class eWatchDecide { DECIDE, WAIT };

/**
 * A ready CCE target starts its cycle only once every radio has a CCE scan read, so the band
 * order compares all radios. WAIT while one is unread and now < decide_by, then DECIDE with
 * what is known. No radio: DECIDE.
 */
eWatchDecide watch_decide(const std::vector<sWatchRadio> &radios,
                          std::chrono::steady_clock::time_point now,
                          std::chrono::steady_clock::time_point decide_by);

/** URI-channel fallback timer. */
struct sFallbackTimer {
    bool armed = false;
    std::chrono::steady_clock::time_point due{};
    size_t failed = 0; ///< Fallback passes that ended without onboarding.
};

/** Arms the timer at bootstrap READY: first fallback at ready + first; resets the count. */
void fallback_timer_arm(sFallbackTimer &timer, std::chrono::steady_clock::time_point ready,
                        std::chrono::seconds first);

/**
 * A fallback pass ended at now without onboarding. The next one is due at
 * now + steps[failed] (the last step repeats) + jitter, and the count increases. jitter is the
 * caller's random 0..max value (never negative), so tests stay deterministic.
 */
void fallback_timer_pass_failed(sFallbackTimer &timer, std::chrono::steady_clock::time_point now,
                                const std::vector<int> &steps, std::chrono::seconds jitter);

/** True when the timer is armed and due at now. */
bool fallback_timer_due(const sFallbackTimer &timer, std::chrono::steady_clock::time_point now);

/** State of the CCE target of one bSTA band, kept between scan reads. */
struct sCceTargetState {
    bool baseline = false;          ///< A read was taken; the first one never counts as rising.
    std::set<uint32_t> fresh_freqs; ///< Fresh safe CCE frequencies of the last read.
    size_t backoff_step = 0;        ///< Failed target cycles since the last rising edge.
    std::chrono::steady_clock::time_point next_allowed{}; ///< No target pass before this.
};

enum class eCceTargetReason {
    NONE,  ///< No fresh safe CCE on the band.
    FRESH, ///< Fresh safe CCE, no new frequency (includes the first read).
    RISING ///< A fresh safe CCE frequency that the previous read did not have.
};

const char *to_string(eCceTargetReason reason);

/** The CCE target of one bSTA band after a scan read. */
struct sCceTarget {
    eCceTargetReason reason = eCceTargetReason::NONE;
    bool ready              = false; ///< reason is not NONE and the backoff has passed.
    std::vector<uint32_t> freqs;     ///< Fresh safe CCE frequencies, ascending, at most max_freqs.
    size_t dropped = 0;              ///< Fresh safe frequencies left out by the cap.
    size_t bssids  = 0;              ///< Fresh CCE entries on safe channels.
    size_t unsafe  = 0;              ///< CCE entries on unsafe channels: never in freqs.
    std::chrono::steady_clock::time_point next_allowed{}; ///< Backoff end when not ready.
    /// Strongest RSSI (dBm) of the counted (fresh safe) entries; only when rssi_known.
    int8_t best_rssi = 0;
    bool rssi_known  = false;
};

/**
 * Rebuilds the target of one bSTA of band from one scan read. An entry counts when its
 * CCE is known and present. Safe channels follow chirp_channel_safe() (DFS, unlisted or other
 * band: unsafe, counted only). A safe entry seen at most freshness ago (known age) adds its
 * frequency. Over max_freqs, the youngest frequencies are kept. A frequency that the previous
 * read did not have is a rising edge (not on the first read): it clears the backoff.
 */
sCceTarget cce_target_update(sCceTargetState &state, const std::vector<sCceScanEntry> &entries,
                             eFreqType band, const ChannelDfsMap &channels,
                             std::chrono::steady_clock::time_point now,
                             std::chrono::seconds freshness, size_t max_freqs);

/**
 * A target cycle ended at now without onboarding. No target pass before
 * now + steps[backoff_step] (the last step repeats, 120 -> 240 -> 480 s); the step increases.
 */
void cce_target_failed(sCceTargetState &state, std::chrono::steady_clock::time_point now,
                       const std::vector<int> &steps);

/** True when a bwl scan RSSI holds a level: negative dBm, not the UINT8_MAX "unknown" marker. */
bool scan_rssi_known(int8_t rssi);

/**
 * The ready targets of a WATCH round, ranked, as indices into targets (candidate band order):
 * more fresh CCE BSSIDs first; then a known RSSI before an unknown one, the stronger first;
 * then the band order. Targets that are not ready are left out.
 */
std::vector<size_t> cce_target_order(const std::vector<sCceTarget> &targets);

} // namespace dpp_enrollee
} // namespace beerocks

#endif // _DPP_CCE_TARGETS_H_
