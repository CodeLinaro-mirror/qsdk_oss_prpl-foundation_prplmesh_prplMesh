/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _DPP_ENROLLEE_CHANNEL_PAIR_H_
#define _DPP_ENROLLEE_CHANNEL_PAIR_H_

#include <bcl/beerocks_defines.h>
#include <beerocks/tlvf/enums/eDfsState.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace beerocks {
namespace dpp_enrollee {

/** @brief Whether the URI gets a channel list (C:). */
enum class eListDecision {
    LIST,   ///< Register with chan_list.
    NO_LIST ///< Register without a list: no chanlist argument, URI has no C:.
};

/**
 * @brief Get the name of a list decision, for logs.
 *
 * @param[in] decision List decision.
 * @return Name of the decision.
 */
const char *to_string(eListDecision decision);

/** @brief URI channel list (C:) chosen for one backhaul EndPoint. */
struct sChannelListSelection {
    /// LIST: the URI gets chan_list; NO_LIST: no channel list.
    eListDecision decision = eListDecision::NO_LIST;
    std::string chan_list;    ///< wpa_supplicant "chan=" form, e.g. "115/36,40,124/149". LIST only.
    size_t channel_count = 0; ///< Number of channels in chan_list.
    const char *reason   = ""; ///< Short text for logs.
};

/** @brief Channel number -> DFS state of ONE radio (the radio of the EndPoint). */
using ChannelDfsMap = std::map<uint8_t, beerocks_message::eDfsState>;

/**
 * @brief Choose the URI channel list (C:) for one backhaul EndPoint.
 *
 * Chooses the URI channel list (C:) for one backhaul EndPoint.
 * band must be the band of the EndPoint's own radio; channel numbers alone do not identify
 * the band (6 GHz reuses 5 GHz numbers such as 149). Deterministic: same input, same output.
 *
 * wpa_supplicant drops disabled, no-IR and radar channels from its chirp list (feed patch z00),
 * so the list holds only channels the radio lists and that need no DFS; a DFS channel would
 * never be chirped on (Easy Connect 6.2.2 allows a list):
 * - 2.4 GHz: every listed channel 1..13 in class 81. Empty list (inventory not known): 81/6.
 *   A non-empty list without any of 1..13: NO_LIST.
 * - 5 GHz (FREQ_5G or FREQ_58G): listed NOT_DFS channels in 115 (36,40,44,48),
 *   124 (149,153,157,161) and 125 (165,169,173,177). pWHM drops non-DFS no-IR channels, so a
 *   listed UNII-4 channel is usable. 52-144 are in no class. None: NO_LIST.
 * - 6 GHz, multi-band or unknown: NO_LIST.
 * Only exact 20 MHz class members are listed (37 or 151 are skipped). Channels are in
 * ascending order; a class is written once before its first channel.
 *
 * @param[in] band Band of the radio of the EndPoint.
 * @param[in] channels Channels of that radio with their DFS state.
 * @return The list decision, the list and the reason.
 */
sChannelListSelection select_bootstrap_channel_list(eFreqType band, const ChannelDfsMap &channels);

/**
 * @brief Count the channels of a "chan=" list ("115/36,40" -> 2, "" -> 0).
 *
 * @param[in] chan_list List in wpa_supplicant "chan=" form.
 * @return Number of channels in chan_list.
 */
size_t count_chan_list_channels(const std::string &chan_list);

/**
 * @brief Check whether a chirp on freq_mhz is allowed on the radio of the EndPoint.
 *
 * Whether a chirp sent on freq_mhz (DPP-TX freq=) is allowed on the EndPoint's radio.
 * Safe only when freq_mhz is a 20 MHz channel center of band and channels lists that channel
 * as NOT_DFS. Unsafe: freq 0 or not a channel of band, a channel the radio does not list, any
 * DFS state (USABLE, AVAILABLE, UNAVAILABLE), or band not FREQ_24G/5G/58G/6G. channels has no
 * no-IR or disabled flag: pWHM leaves disabled and non-DFS no-IR channels out of
 * Radio.PossibleChannels (unlisted, so unsafe) and lists DFS no-IR channels as DFS (unsafe).
 *
 * @param[in] freq_mhz Frequency of the chirp (MHz), DPP-TX freq=.
 * @param[in] band Band of the radio of the EndPoint.
 * @param[in] channels Channels of that radio with their DFS state.
 * @return True when the chirp channel is safe.
 */
bool chirp_channel_safe(uint32_t freq_mhz, eFreqType band, const ChannelDfsMap &channels);

/**
 * @brief List the channels that chirp_channel_safe() accepts.
 *
 * The channels chirp_channel_safe() accepts in channels: the NOT_DFS entries in ascending order,
 * comma separated ("1,5,37"), or "none". For the chirp-safe channel log of a bSTA.
 *
 * @param[in] channels Channels of the radio with their DFS state.
 * @return The NOT_DFS channels ("1,5,37"), or "none".
 */
std::string chirp_safe_channels_string(const ChannelDfsMap &channels);

/**
 * @brief Choose the URI channel list of a CCE target cycle.
 *
 * URI channel list of a CCE target cycle: the target frequencies (MHz, from
 * cce_target_update()) that chirp_channel_safe() accepts on the bSTA, in the
 * select_bootstrap_channel_list() form. wpa_supplicant still adds its default channels and the
 * channels of scanned APs with a CCE (EC 6.2.2), so this only drops the other URI channels.
 * NO_LIST when no frequency is left or the band has no list: the caller then keeps the main
 * bootstrap of the bSTA.
 *
 * @param[in] band Band of the bSTA radio.
 * @param[in] channels Channels of the bSTA radio with their DFS state.
 * @param[in] freqs CCE target frequencies (MHz) of the bSTA.
 * @return The list decision, the list and the reason.
 */
sChannelListSelection select_cce_channel_list(eFreqType band, const ChannelDfsMap &channels,
                                              const std::vector<uint32_t> &freqs);

/** One target bSTA of a CCE target cycle. */
struct sChirpCycleTarget {
    std::string iface;           ///< bSTA interface name.
    std::vector<uint32_t> freqs; ///< CCE frequencies (MHz): the URI list of its passes.
};

/**
 * @brief Get the bSTAs of the running chirp cycle.
 *
 * bSTAs of the running cycle, as indices into ifaces (chirp order). A CCE target cycle
 * (not fallback_cycle) chirps on its targets that are in ifaces only, in target (rank) order;
 * chirp_iteration_members() picks the one of the current iteration. A fallback cycle, or a
 * target cycle without a target in ifaces, uses every bSTA.
 *
 * @param[in] ifaces bSTA interface names in chirp order.
 * @param[in] targets CCE targets of the cycle, in rank order.
 * @param[in] fallback_cycle True for a fallback cycle.
 * @return Indices into ifaces of the cycle bSTAs.
 */
std::vector<size_t> chirp_cycle_members(const std::vector<std::string> &ifaces,
                                        const std::vector<sChirpCycleTarget> &targets,
                                        bool fallback_cycle);

/**
 * @brief Find the CCE target of a bSTA.
 *
 * @param[in] targets CCE targets of the cycle.
 * @param[in] iface bSTA interface name.
 * @return The target of iface, nullptr when iface is not a target.
 */
const sChirpCycleTarget *chirp_cycle_target(const std::vector<sChirpCycleTarget> &targets,
                                            const std::string &iface);

/**
 * @brief Get the number of passes of the running cycle.
 *
 * Passes of the running cycle with these member bSTAs: passes_per_target for each member
 * that is a target, so every target chirps passes_per_target times; passes_per_target when
 * no member is a target (a fallback cycle sweeps the bands, as before).
 *
 * @param[in] members bSTA interface names of the cycle.
 * @param[in] targets CCE targets of the cycle.
 * @param[in] passes_per_target Passes of each target.
 * @return Number of passes of the cycle.
 */
int chirp_cycle_passes(const std::vector<std::string> &members,
                       const std::vector<sChirpCycleTarget> &targets, int passes_per_target);

/**
 * @brief Get the bSTAs of the current iteration of a cycle.
 *
 * bSTAs of the current iteration, as indices into members (the cycle bSTAs, rank order).
 * A CCE target cycle chirps primary first: one target per iteration, the one at rank
 * passes / passes_per_target, so each target chirps passes_per_target passes in a row with
 * the EC 6.2.3 pause between them and its channel gets the next chirp one pause later. A
 * Proxy Agent hands over the stored Auth Request on the next chirp (EasyMesh 5.3.4), which
 * the Configurator retries for about 5 x 10 s only (EC 7.2.3). A target skipped after
 * refused starts gives way to the next ranked target that is not skipped. passes counts the
 * completed passes of the cycle. A fallback cycle, or members that are not targets, keeps
 * every member.
 *
 * @param[in] members bSTA interface names of the cycle, rank order.
 * @param[in] targets CCE targets of the cycle.
 * @param[in] fallback_cycle True for a fallback cycle.
 * @param[in] passes Completed passes of the cycle.
 * @param[in] passes_per_target Passes of each target.
 * @param[in] skipped bSTAs skipped after refused starts.
 * @return Indices into members of the iteration bSTAs.
 */
std::vector<size_t> chirp_iteration_members(const std::vector<std::string> &members,
                                            const std::vector<sChirpCycleTarget> &targets,
                                            bool fallback_cycle, int passes, int passes_per_target,
                                            const std::set<std::string> &skipped);

/**
 * @brief Get the bSTA of a target cycle that restarts right after an answered pass.
 *
 * bSTA of a target cycle that starts right after a spent cycle, "" for none. Only when the
 * last pass got an Auth Request (answered) on ended_iface and fewer than max_restarts such
 * restarts ran since the last WATCH start: the configurator hears that band and a proxy may
 * still hold its Auth Request, so the band skips the target backoff.
 *
 * @param[in] answered True when the last pass got an Auth Request.
 * @param[in] ended_iface bSTA of the last pass.
 * @param[in] restarts Such restarts since the last WATCH start.
 * @param[in] max_restarts Maximum number of such restarts.
 * @return The bSTA to restart on, "" for none.
 */
std::string chirp_answered_restart_iface(bool answered, const std::string &ended_iface,
                                         unsigned restarts, unsigned max_restarts);

/** @brief One scan entry as the CCE watcher reads it (subset of bwl::sScanResult). */
struct sCceScanEntry {
    std::string bssid;                             ///< BSSID of the AP.
    uint8_t channel     = 0;                       ///< Channel of the AP.
    eFreqType band      = eFreqType::FREQ_UNKNOWN; ///< FREQ_UNKNOWN: band of the scanning radio.
    bool cce_known      = false;                   ///< pWHM reported the CCE state.
    bool cce_present    = false;                   ///< The AP advertises a CCE.
    int32_t seen_ms_ago = -1;                      ///< Age at the read; -1 when unknown.
    int8_t rssi         = 0;                       ///< Signal level (dBm); only when rssi_known.
    bool rssi_known     = false;                   ///< pWHM reported the signal level.
};

/**
 * @brief Get the cooldown after failed retry cycles.
 *
 * Cooldown after failed_cycles retry cycles ended without success: steps[failed_cycles], the
 * last step repeats. 0 when steps is empty.
 *
 * @param[in] steps Cooldown steps (seconds).
 * @param[in] failed_cycles Retry cycles that ended without success.
 * @return Cooldown in seconds.
 */
int chirp_retry_cooldown_seconds(const std::vector<int> &steps, size_t failed_cycles);

/**
 * @brief Extend the chirp pass guard after a chirp.
 *
 * Chirp pass guard after the supplicant sent a chirp (DPP-TX type=13) at chirp_sent.
 * The supplicant chirps on the URI channels, its default channels and the channels of scanned
 * APs with a CCE, so the channel count of a pass is not known when it starts. Each chirp moves
 * the guard to chirp_sent + progress, never past pass_start + max_pass and never earlier than
 * the current guard.
 *
 * @param[in] deadline Current pass guard.
 * @param[in] pass_start Start of the pass.
 * @param[in] chirp_sent Time of the chirp (DPP-TX type=13).
 * @param[in] progress Time allowed after each chirp.
 * @param[in] max_pass Maximum length of a pass.
 * @return The new pass guard.
 */
std::chrono::steady_clock::time_point
extend_chirp_pass_deadline(std::chrono::steady_clock::time_point deadline,
                           std::chrono::steady_clock::time_point pass_start,
                           std::chrono::steady_clock::time_point chirp_sent,
                           std::chrono::seconds progress, std::chrono::seconds max_pass);

/**
 * @brief Auto-chirp campaign phase that may hold the WAIT_WPS restart, see
 * chirp_holds_restart().
 */
enum class eChirpHoldPhase {
    NONE,     ///< Idle, cycle backoff, cooldown or done: never holds.
    PASS,     ///< A chirp pass runs; until = pass guard plus grace.
    GAP,      ///< Pause between two passes of one cycle; until = end of the pause plus grace.
    EXCHANGE, ///< DPP exchange after an answered chirp; until = exchange deadline.
    WATCH     ///< CCE watch with scans requested; until = next watch round plus grace.
};

/**
 * @brief Get the name of a hold phase, for logs.
 *
 * @param[in] phase Hold phase.
 * @return Name of the phase.
 */
const char *to_string(eChirpHoldPhase phase);

/**
 * @brief Check whether the auto-chirp campaign holds an expired WAIT_WPS timeout.
 *
 * Whether the auto-chirp campaign holds an expired WAIT_WPS timeout at now. The restart detaches
 * the bSTA HAL, so a running pass loses its chirp events and its pass guard ends it.
 * PASS, GAP and WATCH hold only while the Agent is an unconfigured Enrollee (agent_unconfigured);
 * EXCHANGE holds until its own deadline. Every phase ends at until, so a hold is bounded.
 *
 * @param[in] phase Current campaign phase.
 * @param[in] agent_unconfigured True while the Agent is an unconfigured Enrollee.
 * @param[in] now Current time.
 * @param[in] until End of the phase.
 * @return True when the restart is held.
 */
bool chirp_holds_restart(eChirpHoldPhase phase, bool agent_unconfigured,
                         std::chrono::steady_clock::time_point now,
                         std::chrono::steady_clock::time_point until);

/**
 * @brief Check whether a held timeout reached its hold limit.
 *
 * @param[in] now Current time.
 * @param[in] expired_at Time the timeout expired.
 * @param[in] max_hold Maximum hold time.
 * @return True once the timeout has been held for more than max_hold.
 */
bool chirp_hold_limit_reached(std::chrono::steady_clock::time_point now,
                              std::chrono::steady_clock::time_point expired_at,
                              std::chrono::seconds max_hold);

/**
 * @brief Get the chirp order rank of a bSTA band.
 *
 * Chirp order rank of a bSTA band; lower ranks chirp first. The preferred backhaul band comes
 * first when it names one band, then 5 GHz, 2.4 GHz, 6 GHz and other bands. A Multi-AP
 * backhaul BSS usually runs on 5 GHz, and a configurator may listen for presence announcements
 * on its BSS operating channels only (EC 6.2.4).
 *
 * @param[in] band Band of the bSTA.
 * @param[in] preferred Preferred backhaul band.
 * @return Rank; lower ranks chirp first.
 */
int chirp_band_rank(beerocks::eFreqType band, beerocks::eFreqType preferred);

/**
 * @brief Sort bSTA bands in chirp order, by chirp_band_rank(); equal ranks keep their order.
 *
 * @param[in] bands Bands of the bSTAs.
 * @param[in] preferred Preferred backhaul band.
 * @return Indices into bands in chirp order.
 */
std::vector<size_t> chirp_band_order(const std::vector<beerocks::eFreqType> &bands,
                                     beerocks::eFreqType preferred);

/**
 * @brief EC 6.2.3 chirp iteration of the Enrollee.
 *
 * EC 6.2.3 iteration of the Enrollee: each bSTA chirps its channel list once, then the Enrollee
 * pauses before it repeats. The list and the pause belong to the device, so the iteration covers
 * all bSTAs. Kept by bSTA name: survives refused starts, reordering, RESTART and re-attach.
 */
struct sChirpIteration {
    std::set<std::string> passed;  ///< bSTAs whose pass ended in this iteration (any reason).
    std::set<std::string> skipped; ///< bSTAs skipped after refused starts.
    std::chrono::steady_clock::time_point last_pass_end{}; ///< End of the last pass.
    bool paused = false; ///< No bSTA left: nothing starts before last_pass_end + pause.
};

/** @brief Next pass start: index into the bSTAs, or not before not_before. */
struct sChirpPick {
    bool ready   = false;                               ///< True when a pass can start now.
    size_t index = 0;                                   ///< Index into the bSTAs; only when ready.
    std::chrono::steady_clock::time_point not_before{}; ///< Earliest start; only when not ready.
};

/**
 * @brief Pick the bSTA of the next chirp pass.
 *
 * Picks the bSTA of the next pass from ifaces (chirp order); preferred first when still open.
 * A new iteration begins once pause has passed since the last pass end. Without an open bSTA
 * after a pass end the list is exhausted: no bSTA starts before last_pass_end + pause, also one
 * that becomes eligible meanwhile. With refused starts only, the bSTAs are tried again.
 *
 * @param[in,out] iteration Iteration state.
 * @param[in] ifaces bSTA interface names in chirp order.
 * @param[in] preferred bSTA to pick first when still open.
 * @param[in] now Current time.
 * @param[in] pause EC 6.2.3 pause.
 * @return The pick: the bSTA index, or the earliest start.
 */
sChirpPick chirp_iteration_pick(sChirpIteration &iteration, const std::vector<std::string> &ifaces,
                                const std::string &preferred,
                                std::chrono::steady_clock::time_point now,
                                std::chrono::milliseconds pause);

/**
 * @brief Record the end of a pass on iface (stop, watchdog, failure, exchange end).
 *
 * @param[in,out] iteration Iteration state.
 * @param[in] iface bSTA interface name.
 * @param[in] now Current time.
 */
void chirp_iteration_pass_end(sChirpIteration &iteration, const std::string &iface,
                              std::chrono::steady_clock::time_point now);

/**
 * @brief Skip iface for the rest of the iteration after refused starts; not a pass.
 *
 * @param[in,out] iteration Iteration state.
 * @param[in] iface bSTA interface name.
 */
void chirp_iteration_skip(sChirpIteration &iteration, const std::string &iface);

/**
 * @brief Check whether the iteration is exhausted.
 *
 * @param[in] iteration Iteration state.
 * @param[in] ifaces bSTA interface names.
 * @return True when every bSTA of ifaces ended a pass or was skipped.
 */
bool chirp_iteration_exhausted(const sChirpIteration &iteration,
                               const std::vector<std::string> &ifaces);

/** @brief Why a chirp pass ended; to_string() gives the logged reason. */
enum class eChirpPassEnd {
    COMPLETED,        ///< The supplicant reported DPP-CHIRP-STOPPED.
    WATCHDOG,         ///< The pass guard expired.
    EXCHANGE_TIMEOUT, ///< A chirp-triggered exchange did not finish in time.
    FAILED            ///< The supplicant reported a DPP failure.
};

/**
 * @brief Get the name of a pass end reason, for logs.
 *
 * @param[in] end Pass end reason.
 * @return Name of the reason.
 */
const char *to_string(eChirpPassEnd end);

/**
 * @brief Get the gap before the next pass of a cycle.
 *
 * Gap before the next pass of a cycle. After a clean pass (completed or watchdog) inside an
 * iteration the next band starts after band_switch. The full pause follows the last band of an
 * iteration (EC 6.2.3: pause once all channels are exhausted) and a failed or timed out exchange.
 *
 * @param[in] end Why the pass ended.
 * @param[in] iteration_complete True when the pass was the last of the iteration.
 * @param[in] band_switch Gap before the next band.
 * @param[in] pause EC 6.2.3 pause.
 * @return The gap.
 */
std::chrono::milliseconds chirp_gap_after_pass(eChirpPassEnd end, bool iteration_complete,
                                               std::chrono::milliseconds band_switch,
                                               std::chrono::milliseconds pause);

/** @brief Scan lead per bSTA name, see chirp_scan_lead_update(). */
using ChirpScanLeads = std::map<std::string, std::chrono::milliseconds>;

/**
 * @brief Record the first chirp of a pass and update the scan lead of the bSTA.
 *
 * Records the first chirp of a pass on iface, first_chirp after the pass start, and returns the
 * new scan lead of iface. pWHM starts one chirp iteration per call, so wpa_supplicant scans
 * before the first chirp of every pass. The lead is first_chirp - margin, clamped to
 * [0, max_lead]; a new sample only lowers it, so the lead follows the shortest scan seen.
 *
 * @param[in,out] leads Scan leads per bSTA.
 * @param[in] iface bSTA interface name.
 * @param[in] first_chirp Time from the pass start to its first chirp.
 * @param[in] margin Margin taken off the sample.
 * @param[in] max_lead Maximum scan lead.
 * @return The new scan lead of iface.
 */
std::chrono::milliseconds chirp_scan_lead_update(ChirpScanLeads &leads, const std::string &iface,
                                                 std::chrono::milliseconds first_chirp,
                                                 std::chrono::milliseconds margin,
                                                 std::chrono::milliseconds max_lead);

/**
 * @brief Get the pause before the next iteration, less the scan lead.
 *
 * EC 6.2.3 pause before the next iteration on ifaces, less the smallest scan lead of ifaces:
 * the supplicant scan of the next pass runs inside the pause and its first chirp still comes
 * at least pause after the last pass end. A bSTA without a lead counts as 0, an empty ifaces
 * gives the full pause; never below 0.
 *
 * @param[in] leads Scan leads per bSTA.
 * @param[in] ifaces bSTA interface names of the next iteration.
 * @param[in] pause EC 6.2.3 pause.
 * @return The pause to wait.
 */
std::chrono::milliseconds chirp_effective_pause(const ChirpScanLeads &leads,
                                                const std::vector<std::string> &ifaces,
                                                std::chrono::seconds pause);

/**
 * @brief Get the bSTA whose supplicant chirp the Agent owns.
 *
 * bSTA whose supplicant chirp the Agent owns, "" when none. A running pass owns the chirp on its
 * bSTA (in_pass, pass_iface). An Auth Request that interrupted a pass keeps that ownership until
 * it is answered or dropped (auth_pending_after_pass, auth_prev_iface): wpa_supplicant may still
 * chirp on the pass bSTA. An exchange, a pause or a finished campaign owns no chirp.
 *
 * @param[in] in_pass True while a chirp pass runs.
 * @param[in] pass_iface bSTA of the pass.
 * @param[in] auth_pending_after_pass True while an Auth Request that interrupted a pass is pending.
 * @param[in] auth_prev_iface bSTA of the interrupted pass.
 * @return The bSTA, "" when none.
 */
std::string owned_chirp_iface(bool in_pass, const std::string &pass_iface,
                              bool auth_pending_after_pass, const std::string &auth_prev_iface);

/** @brief CCE scan requests of one bSTA in WATCH. */
struct sWatchScanRequests {
    unsigned sent    = 0; ///< Scan requests sent.
    unsigned started = 0; ///< Scans started by pWHM (STARTED).
};

/**
 * @brief WATCH round counters for the round log.
 *
 * WATCH round counters for the round log. Diagnostics only: no decision reads them.
 * The Agent keeps them for its lifetime, across RESTART and cooldowns.
 */
struct sWatchRoundStats {
    unsigned rounds      = 0; ///< WATCH rounds run.
    unsigned no_eligible = 0; ///< Rounds with no eligible bSTA (none listed).
    std::map<std::string, sWatchScanRequests> requests; ///< Keyed by sta_iface.
};

/**
 * @brief Count one WATCH round.
 *
 * @param[in,out] stats WATCH round counters.
 * @param[in] eligible Number of eligible bSTAs of the round.
 */
void watch_round_record(sWatchRoundStats &stats, std::size_t eligible);

/**
 * @brief Count one CCE scan request.
 *
 * @param[in,out] stats WATCH round counters.
 * @param[in] sta_iface bSTA interface name.
 * @param[in] started True when pWHM started the scan.
 */
void watch_round_record_request(sWatchRoundStats &stats, const std::string &sta_iface,
                                bool started);

/**
 * @brief Format the scan requests per bSTA, for the round log.
 *
 * @param[in] stats WATCH round counters.
 * @return "iface:started/sent" entries separated by spaces; "-" when there are none.
 */
std::string watch_round_requests_string(const sWatchRoundStats &stats);

/**
 * @brief Build a ChannelDfsMap from a radio channel map.
 *
 * @tparam ChannelInfoMap Map of channel number to a value with a dfs_state member.
 * @param[in] channels_list Channels of the radio (for example AgentDB::sRadio::channels_list).
 * @return Channel number -> DFS state of the radio.
 */
template <typename ChannelInfoMap>
ChannelDfsMap make_channel_dfs_map(const ChannelInfoMap &channels_list)
{
    ChannelDfsMap out;
    for (const auto &entry : channels_list) {
        out[entry.first] = entry.second.dfs_state;
    }
    return out;
}

/**
 * @brief Check whether a target cycle pass chirps the CCE-scoped list instead of the main list.
 *
 * True for a CCE (not fallback) cycle, on its target bSTA, with a CCE list that differs from
 * the main list.
 *
 * @param[in] fallback_cycle True for a fallback cycle.
 * @param[in] is_target_iface True when the bSTA is a target of the cycle.
 * @param[in] scoped CCE-scoped list of the bSTA.
 * @param[in] main_chan_list Main list of the bSTA.
 * @return True when the pass chirps the CCE-scoped list.
 */
bool use_cce_channel_list(bool fallback_cycle, bool is_target_iface,
                          const sChannelListSelection &scoped, const std::string &main_chan_list);

/** @brief Validation of a cached CCE bootstrap; mirrors bwl::sta_dpp::eBootstrapValidation. */
enum class eCceValidation {
    VALID,      ///< The supplicant still has the cached ID.
    INVALID,    ///< The cached ID is no longer usable.
    UNAVAILABLE ///< pWHM could not be read.
};

/** @brief Where the bootstrap ID of a CCE target pass comes from. */
enum class eCceBootstrapSource {
    MAIN_UNAVAILABLE, ///< pWHM unreadable during validation: main ID, cache kept.
    MAIN_BACKOFF,     ///< No cached ID, registration backoff runs: main ID.
    MAIN_REJECTED,    ///< Registration failed or rejected: main ID, backoff armed.
    CACHED,           ///< Cached ID: validated, or no validation due.
    REGISTERED        ///< New ID registered and cached.
};

/** @brief Result of resolve_cce_bootstrap(). */
struct sCceBootstrapPick {
    /// Where the ID comes from.
    eCceBootstrapSource source = eCceBootstrapSource::MAIN_REJECTED;
    uint32_t id                = 0; ///< 0: chirp the main ID (and the main list).
    uint32_t stale_id          = 0; ///< Cached ID dropped as INVALID, 0 when none.
    std::string stale_reason;       ///< Why the stale ID was dropped.
};

/**
 * @brief Pick the CCE-scoped bootstrap ID of a target pass.
 *
 * Picks the CCE-scoped bootstrap ID of a target pass. The cache (fields id, uri,
 * validation_required, retry_after) is updated in place. No I/O here:
 * validate(id, uri, reason) -> eCceValidation reads pWHM; register_id(id, uri) -> bool
 * registers the key with the CCE list and returns true only for an accepted registration.
 * A cached ID is validated before every reuse: the supplicant can lose its bootstrap IDs (it
 * restarts, pWHM resets the GeneratedURI rows) while the HAL attachment and the channel list
 * stay the same, so validation_required alone does not show the loss. An INVALID ID is
 * dropped and registered again in the same call.
 * A failed registration arms retry_after = now + retry; until then the main ID is used.
 *
 * @tparam Cache Cache type with the fields id, uri, validation_required and retry_after.
 * @tparam Validate Callable validate(id, uri, reason) -> eCceValidation.
 * @tparam Register Callable register_id(id, uri) -> bool.
 * @param[in,out] cache Cached CCE bootstrap of the bSTA.
 * @param[in] now Current time.
 * @param[in] retry Registration backoff after a failed registration.
 * @param[in] validate Validates a cached ID.
 * @param[in] register_id Registers a new ID with the CCE list.
 * @return The pick: the ID to chirp and its source.
 */
template <typename Cache, typename Validate, typename Register>
sCceBootstrapPick resolve_cce_bootstrap(Cache &cache, std::chrono::steady_clock::time_point now,
                                        std::chrono::seconds retry, Validate &&validate,
                                        Register &&register_id)
{
    sCceBootstrapPick pick;
    if (cache.id) {
        std::string reason;
        const eCceValidation status = validate(cache.id, cache.uri, reason);
        if (status == eCceValidation::UNAVAILABLE) {
            pick.source = eCceBootstrapSource::MAIN_UNAVAILABLE;
            return pick;
        }
        if (status == eCceValidation::INVALID) {
            pick.stale_id     = cache.id;
            pick.stale_reason = std::move(reason);
            cache.id          = 0;
            cache.uri.clear();
        }
        cache.validation_required = status != eCceValidation::VALID;
    }
    if (cache.id) {
        pick.source = eCceBootstrapSource::CACHED;
        pick.id     = cache.id;
        return pick;
    }
    if (now < cache.retry_after) {
        pick.source = eCceBootstrapSource::MAIN_BACKOFF;
        return pick;
    }
    cache.retry_after = now + retry;
    uint32_t id       = 0;
    std::string uri;
    if (!register_id(id, uri) || !id) {
        pick.source = eCceBootstrapSource::MAIN_REJECTED;
        return pick;
    }
    cache.id                  = id;
    cache.uri                 = std::move(uri);
    cache.validation_required = false;
    pick.source               = eCceBootstrapSource::REGISTERED;
    pick.id                   = id;
    return pick;
}

} // namespace dpp_enrollee
} // namespace beerocks

#endif // _DPP_ENROLLEE_CHANNEL_PAIR_H_
