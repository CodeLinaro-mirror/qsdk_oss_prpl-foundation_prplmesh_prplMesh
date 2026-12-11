/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "dpp_enrollee_chirp_campaign.h"

#include <bcl/beerocks_utils.h>
#include <easylogging++.h>
#include <tlvf/tlvftypes.h>

#include <openssl/crypto.h>

#include <algorithm>
#include <utility>

namespace beerocks {
namespace dpp_enrollee {

DppEnrolleeChirpCampaign::DppEnrolleeChirpCampaign(DppChirpHost &host,
                                                   const DppEnrolleeKeyStore &key_store,
                                                   std::function<Clock::time_point()> now)
    : m_host(host), m_key_store(key_store), m_now(std::move(now))
{
}

void DppEnrolleeChirpCampaign::backhaul_connected(const std::string &iface)
{
    if (m_campaign.state != eDppChirpState::DONE) {
        LOG(INFO) << "DPP auto-chirp DONE: backhaul connected on iface=" << iface;
        m_campaign.state = eDppChirpState::DONE;
    }
    m_campaign.restart_bsta = false;
}

bool DppEnrolleeChirpCampaign::take_restart_bsta()
{
    if (!m_campaign.restart_bsta) {
        return false;
    }
    m_campaign.restart_bsta = false;
    return true;
}

bool DppEnrolleeChirpCampaign::holds_wait_wps(Clock::time_point expired_at)
{
    const auto &campaign = m_campaign;
    auto phase           = eChirpHoldPhase::NONE;
    auto until           = campaign.deadline;
    switch (campaign.state) {
    case eDppChirpState::PASS:
        // The grace covers the tick in which run() ends an expired pass.
        phase = eChirpHoldPhase::PASS;
        until = campaign.deadline + std::chrono::seconds(DPP_CHIRP_HOLD_GRACE_SECONDS);
        break;
    case eDppChirpState::PAUSE:
        // Set for the pause between two passes of a cycle only, not for the cycle backoff.
        phase = eChirpHoldPhase::GAP;
        until = campaign.hold_until;
        break;
    case eDppChirpState::EXCHANGE:
        // Bounded here too, independent of when run() closes the exchange.
        phase = eChirpHoldPhase::EXCHANGE;
        break;
    case eDppChirpState::WATCH:
        // A restart drops the bSTA and the CCE scan results of the round; hold until the next
        // round reads them. No scan requested (no bSTA): the restart is the recovery.
        if (campaign.watch_scanning) {
            phase = eChirpHoldPhase::WATCH;
            until = campaign.deadline + std::chrono::seconds(DPP_CHIRP_HOLD_GRACE_SECONDS);
        }
        break;
    default:
        break;
    }
    const auto now = m_now();
    if (!chirp_holds_restart(phase, m_host.agent_unconfigured(), now, until)) {
        return false;
    }
    if (chirp_hold_limit_reached(now, expired_at,
                                 std::chrono::seconds(DPP_CHIRP_HOLD_MAX_SECONDS))) {
        LOG(WARNING) << "DPP auto-chirp held the WAIT_WPS timeout for more than "
                     << DPP_CHIRP_HOLD_MAX_SECONDS << " s; restart anyway";
        return false;
    }
    if (m_dpp_hold_logged_for != expired_at) {
        m_dpp_hold_logged_for = expired_at;
        LOG(INFO) << "WAIT_WPS timeout deferred by DPP auto-chirp phase=" << to_string(phase)
                  << " iface=" << (campaign.iface.empty() ? "-" : campaign.iface);
    }
    return true;
}

void DppEnrolleeChirpCampaign::run()
{
    auto &campaign = m_campaign;
    if (!DPP_AUTO_CHIRP_ENABLED || campaign.state == eDppChirpState::DONE) {
        return;
    }
    const auto now = m_now();
    if (now < campaign.deadline) {
        return;
    }
    if (campaign.state == eDppChirpState::PASS) {
        end_dpp_chirp_pass(eChirpPassEnd::WATCHDOG, true);
        return;
    }
    if (campaign.state == eDppChirpState::EXCHANGE) {
        // A received configuration that never led to Connected is not usable (e.g. a fronthaul
        // 'sta' object). The supplicant keeps retrying that network, so restart the bSTA: the
        // re-attach drops it and the next pass retries this band after the settle time.
        const bool conf_unusable = campaign.conf_received;
        // Log before end_dpp_chirp_pass(): it clears campaign.iface.
        if (conf_unusable) {
            LOG(WARNING) << "DPP auto-chirp configuration not usable iface=" << campaign.iface
                         << ": no connection within " << DPP_CHIRP_EXCHANGE_WAIT_SECONDS
                         << " s, restart bSTA and re-chirp";
        }
        end_dpp_chirp_pass(eChirpPassEnd::EXCHANGE_TIMEOUT, true);
        if (conf_unusable) {
            campaign.restart_bsta = true;
        }
        return;
    }
    // IDLE, PAUSE or WATCH: act while the Agent is still an unconfigured Enrollee.
    // Waiting for eligibility does not use the budget.
    campaign.deadline = now + std::chrono::seconds(DPP_CHIRP_RECHECK_SECONDS);
    if (!m_host.chirp_allowed() || !m_host.agent_unconfigured()) {
        campaign.watch_scanning   = false;
        campaign.watch_scans      = {};
        campaign.watch_early_read = false;
        campaign.decide_by        = {};
        campaign.watch_scan_read.clear();
        return;
    }
    const auto candidates = dpp_chirp_candidates(now);
    if (campaign.state == eDppChirpState::IDLE) {
        if (candidates.empty()) {
            return;
        }
        // READY: watch first; the first fallback on the URI channels is due later.
        fallback_timer_arm(campaign.fallback, now,
                           std::chrono::seconds(DPP_CHIRP_FALLBACK_FIRST_SECONDS));
        watch_cadence_boost(campaign.cadence, now,
                            std::chrono::seconds(DPP_CHIRP_WATCH_FAST_WINDOW_SECONDS));
        campaign.state = eDppChirpState::WATCH;
        LOG(INFO) << "DPP auto-chirp WATCH first, fallback in " << DPP_CHIRP_FALLBACK_FIRST_SECONDS
                  << " s";
        campaign.watch_scan_read.clear();
        campaign.decide_by = {};
    }
    if (campaign.state == eDppChirpState::WATCH) {
        run_dpp_watch_round(candidates, now);
        return;
    }
    // Candidates are band ordered. A refused start retries the same bSTA; each bSTA chirps
    // once per iteration, then the Enrollee pauses (EC 6.2.3).
    // A CCE target cycle chirps on its target bSTAs only, primary first: one target per
    // iteration in rank order, DPP_CHIRP_PASSES_PER_CYCLE passes each, the EC 6.2.3 pause
    // after every pass (see chirp_iteration_members()). A fallback cycle sweeps every band.
    std::vector<std::string> all_ifaces;
    for (const auto &candidate : candidates) {
        all_ifaces.push_back(candidate.iface);
    }
    const auto members = chirp_cycle_members(all_ifaces, campaign.targets, campaign.fallback_cycle);
    std::vector<std::string> cycle_ifaces;
    for (const auto index : members) {
        cycle_ifaces.push_back(all_ifaces[index]);
    }
    const auto active = chirp_iteration_members(
        cycle_ifaces, campaign.targets, campaign.fallback_cycle, campaign.passes,
        DPP_CHIRP_PASSES_PER_CYCLE, campaign.iteration.skipped);
    std::vector<std::string> ifaces;
    for (const auto index : active) {
        ifaces.push_back(cycle_ifaces[index]);
    }
    // The pause ends early by the scan lead: the supplicant scan of the next pass runs inside
    // it, its first chirp still comes a full pause after the last pass end.
    const auto pick = chirp_iteration_pick(campaign.iteration, ifaces, campaign.retry_iface, now,
                                           dpp_chirp_pause(ifaces));
    if (!pick.ready) {
        campaign.deadline = pick.not_before;
        // Keep the WAIT_WPS hold of a pause inside a cycle up to the deferred start.
        if (campaign.hold_until != Clock::time_point{}) {
            campaign.hold_until =
                std::max(campaign.hold_until,
                         pick.not_before + std::chrono::seconds(DPP_CHIRP_HOLD_GRACE_SECONDS));
        }
        return;
    }
    const auto &candidate = candidates[members[active[pick.index]]];
    const auto &iface     = candidate.iface;
    std::string chan_list;
    const auto id = dpp_cycle_bootstrap_id(candidate, now, chan_list);
    if (!m_host.chirp_start(candidate.iface, id)) {
        // Do not starve the other bands behind a bSTA that keeps refusing.
        if (++campaign.start_failures >= DPP_CHIRP_START_FAILURES_BEFORE_SKIP) {
            campaign.start_failures = 0;
            chirp_iteration_skip(campaign.iteration, iface);
        }
        campaign.deadline = now + std::chrono::seconds(DPP_CHIRP_RETRY_SECONDS);
        return;
    }
    campaign.start_failures   = 0;
    campaign.cycle_ifaces     = std::move(cycle_ifaces);
    campaign.iteration_ifaces = std::move(ifaces);
    campaign.retry_iface.clear();
    // wpa_supplicant scans, then chirps and listens about 2 s per channel: URI channels, its
    // default channels and the channels of scanned APs with a CCE. The start guard covers the
    // URI channels; each chirp sent (DPP-TX type=13) extends it, see handle_enrollee_event().
    const auto uri_channels = static_cast<int>(count_chan_list_channels(chan_list));
    campaign.state          = eDppChirpState::PASS;
    campaign.iface          = iface;
    campaign.pass_start     = now;
    campaign.deadline       = now + std::chrono::seconds(DPP_CHIRP_PASS_WATCHDOG_SECONDS +
                                                   DPP_CHIRP_SECS_PER_URI_CHANNEL * uri_channels);
    // A pass that opens an iteration keeps the EC 6.2.3 pause after the last pass end; its
    // first chirp checks it, see handle_enrollee_event().
    campaign.pause_from =
        campaign.iteration.passed.empty() ? campaign.iteration.last_pass_end : Clock::time_point{};
    const auto lead = campaign.scan_leads.find(iface);
    const std::string trigger =
        campaign.fallback_cycle
            ? "schedule fallback=" + std::to_string(campaign.fallback.failed + 1)
            : "cce target=" + iface;
    LOG(INFO) << "DPP auto-chirp START iface=" << iface << " id=" << id
              << " uri_channels=" << uri_channels
              << " chan=" << (chan_list.empty() ? "none" : chan_list)
              << " pass=" << campaign.passes + 1 << "/" << dpp_cycle_passes()
              << " trigger=" << trigger
              << " lead_ms=" << (lead == campaign.scan_leads.end() ? 0 : lead->second.count());
}

void DppEnrolleeChirpCampaign::stop_owned(const char *reason)
{
    const auto iface = owned_iface();
    if (iface.empty()) {
        return;
    }
    const auto stop    = m_host.chirp_stop(iface);
    const char *result = stop == eChirpStopResult::NO_HAL
                             ? "no-hal"
                             : stop == eChirpStopResult::OK ? "ok" : "failed";
    LOG(DEBUG) << "DPP auto-chirp owned stop iface=" << iface << " reason=" << reason
               << " result=" << result;
    auto &campaign = m_campaign;
    // No pass is counted, but the bSTA chirped: it counts for the EC 6.2.3 pause and chirps
    // first again once allowed.
    chirp_iteration_pass_end(campaign.iteration, iface, m_now());
    campaign.retry_iface     = iface;
    campaign.state           = eDppChirpState::PAUSE;
    campaign.deadline        = m_now();
    campaign.hold_until      = {};
    campaign.chirps          = 0;
    campaign.conf_received   = false;
    campaign.auth_pending    = false;
    campaign.auth_prev_state = eDppChirpState::IDLE;
    campaign.iface.clear();
    campaign.auth_prev_iface.clear();
}

std::string DppEnrolleeChirpCampaign::owned_iface() const
{
    const auto &campaign = m_campaign;
    return owned_chirp_iface(campaign.state == eDppChirpState::PASS, campaign.iface,
                             campaign.state == eDppChirpState::EXCHANGE && campaign.auth_pending &&
                                 campaign.auth_prev_state == eDppChirpState::PASS,
                             campaign.auth_prev_iface);
}

int DppEnrolleeChirpCampaign::dpp_cycle_passes() const
{
    const auto &campaign = m_campaign;
    return chirp_cycle_passes(campaign.cycle_ifaces, campaign.targets, DPP_CHIRP_PASSES_PER_CYCLE);
}

uint32_t DppEnrolleeChirpCampaign::dpp_cycle_bootstrap_id(const sDppChirpCandidate &candidate,
                                                          Clock::time_point now,
                                                          std::string &chan_list)
{
    const auto &campaign = m_campaign;
    const auto &main     = *candidate.bootstrap;
    const auto &iface    = candidate.iface;
    chan_list            = main.chan_list;
    const auto *target   = chirp_cycle_target(campaign.targets, iface);
    const auto freqs     = target ? target->freqs : std::vector<uint32_t>{};
    const auto scoped    = select_cce_channel_list(candidate.band, candidate.channels, freqs);
    if (!use_cce_channel_list(campaign.fallback_cycle, target != nullptr, scoped, main.chan_list)) {
        return main.id;
    }
    auto &cache = m_dpp_cce_bootstraps[iface];
    if (cache.observe_attachment(main.generation, scoped.chan_list)) {
        cache.retry_after = {};
    }
    auto validate = [&](uint32_t id, const std::string &uri, std::string &reason) {
        const auto status = m_host.validate_bootstrap(iface, id, uri, reason);
        if (status == bwl::sta_dpp::eBootstrapValidation::VALID) {
            return eCceValidation::VALID;
        }
        if (status == bwl::sta_dpp::eBootstrapValidation::INVALID) {
            return eCceValidation::INVALID;
        }
        return eCceValidation::UNAVAILABLE;
    };
    // The key copy lives only in this call and is cleansed before the result is checked.
    auto register_id = [&](uint32_t &id, std::string &uri) {
        PrivateKeyCopy key;
        if (!m_key_store.get_private_key_hex(key.value)) {
            return false;
        }
        bwl::sta_dpp::sBootstrapResult result;
        const bool registered = m_host.bootstrap_gen(iface, key.value, scoped.chan_list, result);
        if (!key.value.empty())
            OPENSSL_cleanse(&key.value[0], key.value.size());
        key.value.clear();
        if (!registered || !result.ok || !uri_matches_key(result.uri, m_key_store)) {
            return false;
        }
        id  = result.id;
        uri = result.uri;
        return true;
    };
    const auto pick = resolve_cce_bootstrap(
        cache, now, std::chrono::seconds(DPP_CHIRP_RETRY_SECONDS), validate, register_id);
    if (pick.stale_id) {
        LOG(INFO) << "DPP bootstrap CCE STALE iface=" << iface << " id=" << pick.stale_id
                  << " reason=" << pick.stale_reason;
    }
    if (pick.source == eCceBootstrapSource::MAIN_REJECTED) {
        LOG(WARNING) << "DPP bootstrap CCE registration rejected iface=" << iface
                     << ", main list kept";
    } else if (pick.source == eCceBootstrapSource::REGISTERED) {
        LOG(INFO) << "DPP bootstrap CCE READY iface=" << iface << " id=" << pick.id
                  << " chan=" << scoped.chan_list << " uri=" << cache.uri;
    }
    if (!pick.id) {
        return main.id;
    }
    chan_list = scoped.chan_list;
    return pick.id;
}

std::chrono::milliseconds
DppEnrolleeChirpCampaign::dpp_chirp_pause(const std::vector<std::string> &ifaces) const
{
    return chirp_effective_pause(m_campaign.scan_leads, ifaces,
                                 std::chrono::seconds(DPP_CHIRP_PAUSE_SECONDS));
}

void DppEnrolleeChirpCampaign::end_dpp_chirp_pass(eChirpPassEnd end, bool stop_supplicant_chirp)
{
    auto &campaign = m_campaign;
    const auto now = m_now();
    // A chirp-triggered exchange shows that the configurator hears this band.
    const bool answered = campaign.state == eDppChirpState::EXCHANGE;
    LOG(INFO) << "DPP auto-chirp pass end iface=" << campaign.iface << " reason=" << to_string(end)
              << " chirps=" << campaign.chirps;
    // The Agent gave up on this pass (timeout/failure): stop the supplicant too, otherwise it
    // keeps chirping through the pause/backoff. DPP_STOP_CHIRP is idempotent, and the late
    // DPP-CHIRP-STOPPED it may trigger is ignored because the state is no longer PASS.
    if (stop_supplicant_chirp && !campaign.iface.empty()) {
        const auto stop = m_host.chirp_stop(campaign.iface);
        if (stop != eChirpStopResult::NO_HAL) {
            LOG(DEBUG) << "DPP auto-chirp supplicant stop iface=" << campaign.iface
                       << " result=" << (stop == eChirpStopResult::OK ? "ok" : "failed");
        }
    }
    auto ended_iface = std::move(campaign.iface);
    if (!ended_iface.empty()) {
        chirp_iteration_pass_end(campaign.iteration, ended_iface, now);
    }
    campaign.chirps        = 0;
    campaign.conf_received = false;
    campaign.auth_pending  = false;
    if (++campaign.passes < dpp_cycle_passes()) {
        // Band switch inside an iteration, full pause after its last band or a failed pass.
        const auto gap = chirp_gap_after_pass(
            end, chirp_iteration_exhausted(campaign.iteration, campaign.iteration_ifaces),
            std::chrono::seconds(DPP_CHIRP_BAND_SWITCH_SECONDS),
            dpp_chirp_pause(campaign.iteration_ifaces));
        if (answered) {
            campaign.retry_iface = std::move(ended_iface); // the next iteration starts on this band
        }
        // The WAIT_WPS restart waits for the next pass; the grace fits one refused chirp start.
        const auto grace    = std::chrono::seconds(DPP_CHIRP_HOLD_GRACE_SECONDS);
        campaign.state      = eDppChirpState::PAUSE;
        campaign.deadline   = now + gap;
        campaign.hold_until = campaign.deadline + grace;
        return;
    }
    // The cycle is spent. An answered last pass keeps its band: a target cycle on it starts
    // after the EC 6.2.3 pause instead of the target backoff (bounded per WATCH start).
    const auto restart_iface = chirp_answered_restart_iface(
        answered, ended_iface, campaign.answered_restarts, DPP_CHIRP_ANSWERED_RESTARTS_MAX);
    std::vector<uint32_t> restart_freqs;
    const auto *restart_target = chirp_cycle_target(campaign.targets, restart_iface);
    if (!campaign.fallback_cycle && restart_target) {
        restart_freqs = restart_target->freqs;
    }
    end_dpp_retry_cycle("cycle spent");
    if (restart_iface.empty()) {
        return;
    }
    campaign.answered_restarts++;
    campaign.fallback_cycle = false;
    campaign.targets        = {{restart_iface, std::move(restart_freqs)}};
    campaign.retry_iface    = restart_iface;
    campaign.state          = eDppChirpState::PAUSE;
    campaign.deadline       = now; // the iteration pick defers the start to the pause end
    campaign.hold_until =
        now + std::chrono::seconds(DPP_CHIRP_PAUSE_SECONDS + DPP_CHIRP_HOLD_GRACE_SECONDS);
    LOG(INFO) << "DPP auto-chirp RETRY trigger=answered iface=" << restart_iface
              << " freqs=" << freqs_string(campaign.targets.front().freqs)
              << " restart=" << campaign.answered_restarts << "/"
              << DPP_CHIRP_ANSWERED_RESTARTS_MAX;
}

void DppEnrolleeChirpCampaign::handle_enrollee_event(const std::string &iface,
                                                     bwl::sta_dpp::eEnrolleeEvent type,
                                                     uint32_t freq)
{
    using eEvent   = bwl::sta_dpp::eEnrolleeEvent;
    auto &campaign = m_campaign;
    if (type == eEvent::NONE) {
        return;
    }
    // Only the bSTA of the running pass or exchange changes the campaign. Late or foreign
    // events (IDLE, PAUSE, WATCH, DONE, another bSTA) change nothing, so a request on
    // another bSTA cannot take the exchange over or end the pass.
    const bool active =
        (campaign.state == eDppChirpState::PASS || campaign.state == eDppChirpState::EXCHANGE) &&
        !campaign.iface.empty();
    if (!active || campaign.iface != iface) {
        LOG(DEBUG) << "DPP auto-chirp event ignored iface=" << iface
                   << " event=" << static_cast<int>(type)
                   << " state=" << dpp_chirp_state_name(campaign.state)
                   << " campaign_iface=" << campaign.iface;
        return;
    }
    const auto now = m_now();
    switch (type) {
    case eEvent::AUTH_REQUEST_RX:
        // The supplicant stops the chirp on any Auth Request; wait briefly for AUTH-SUCCESS.
        // Reported before its own key check: keep the pass in case of an ignore.
        if (campaign.state == eDppChirpState::PASS) {
            campaign.auth_pending       = true;
            campaign.auth_prev_state    = campaign.state;
            campaign.auth_prev_iface    = campaign.iface;
            campaign.auth_prev_deadline = campaign.deadline;

            campaign.state    = eDppChirpState::EXCHANGE;
            campaign.deadline = now + std::chrono::seconds(DPP_CHIRP_AUTH_WAIT_SECONDS);
            LOG(INFO) << "DPP auto-chirp EXCHANGE iface=" << iface;
        } else {
            // No ignore came for the first request: a real exchange. A later one is about this.
            campaign.auth_pending = false;
        }
        break;
    case eEvent::AUTH_REQUEST_IGNORED:
        // Not for this Enrollee (another bootstrapping key or PKEX peer): back to the saved
        // state, its deadline kept running.
        if (campaign.state == eDppChirpState::EXCHANGE && campaign.auth_pending) {
            campaign.auth_pending = false;
            campaign.state        = campaign.auth_prev_state;
            campaign.iface        = campaign.auth_prev_iface;
            campaign.deadline     = campaign.auth_prev_deadline;
            LOG(INFO) << "DPP auto-chirp Auth Request not for this Enrollee iface=" << iface;
            if (campaign.state == eDppChirpState::PASS) {
                // The request stopped the chirp, but the pass did not fail: no band retry.
                end_dpp_chirp_pass(eChirpPassEnd::COMPLETED, true);
            }
        }
        break;
    case eEvent::AUTH_SUCCESS:
        campaign.auth_pending = false;
        campaign.state        = eDppChirpState::EXCHANGE;
        campaign.deadline     = now + std::chrono::seconds(DPP_CHIRP_EXCHANGE_WAIT_SECONDS);
        break;
    case eEvent::CONF_RECEIVED:
        // Connected ends the campaign; otherwise the EXCHANGE timeout restarts the bSTA.
        campaign.state         = eDppChirpState::EXCHANGE;
        campaign.deadline      = now + std::chrono::seconds(DPP_CHIRP_EXCHANGE_WAIT_SECONDS);
        campaign.conf_received = true;
        campaign.auth_pending  = false;
        break;
    case eEvent::CHIRP_TX:
        // One per chirp channel. Progress keeps the pass alive while the supplicant goes
        // through channels the start guard does not count (scanned APs with a CCE).
        if (campaign.state != eDppChirpState::PASS) {
            LOG(DEBUG) << "DPP auto-chirp chirp during the exchange iface=" << iface;
            break;
        }
        if (campaign.chirps == 0) {
            // The supplicant scans before the first chirp of a pass: that delay sets the scan
            // lead of the bSTA. A first chirp inside the EC 6.2.3 pause drops its lead.
            const auto first_chirp =
                std::chrono::duration_cast<std::chrono::milliseconds>(now - campaign.pass_start);
            const auto lead =
                chirp_scan_lead_update(campaign.scan_leads, iface, first_chirp,
                                       std::chrono::milliseconds(DPP_CHIRP_SCAN_LEAD_MARGIN_MS),
                                       std::chrono::seconds(DPP_CHIRP_SCAN_LEAD_MAX_SECONDS));
            if (campaign.pause_from != Clock::time_point{}) {
                const auto gap = std::chrono::duration_cast<std::chrono::milliseconds>(
                    now - campaign.pause_from);
                if (gap >= std::chrono::seconds(DPP_CHIRP_PAUSE_SECONDS)) {
                    LOG(INFO) << "DPP auto-chirp pause check iface=" << iface
                              << " gap_ms=" << gap.count() << " result=ok"
                              << " first_chirp_ms=" << first_chirp.count()
                              << " lead_ms=" << lead.count();
                } else {
                    campaign.scan_leads[iface] = std::chrono::milliseconds(0);
                    LOG(WARNING) << "DPP auto-chirp pause check iface=" << iface
                                 << " gap_ms=" << gap.count() << " result=short"
                                 << " first_chirp_ms=" << first_chirp.count() << " lead_ms=0";
                }
            }
        }
        ++campaign.chirps;
        campaign.deadline =
            extend_chirp_pass_deadline(campaign.deadline, campaign.pass_start, now,
                                       std::chrono::seconds(DPP_CHIRP_TX_PROGRESS_SECONDS),
                                       std::chrono::seconds(DPP_CHIRP_PASS_MAX_SECONDS));
        if (freq == 0) {
            LOG(DEBUG) << "DPP auto-chirp chirp without frequency iface=" << iface
                       << ": not checked";
            break;
        }
        // The supplicant drops disabled, no-IR and radar channels from its chirp list (hostap
        // feed patch z00); a chirp on a channel the classifier rejects is only logged.
        if (!dpp_chirp_freq_safe(iface, freq)) {
            LOG(WARNING) << "DPP auto-chirp chirp on a channel that is not chirp-safe iface="
                         << iface << " freq=" << freq;
        }
        break;
    case eEvent::CHIRP_STOPPED:
        if (campaign.state == eDppChirpState::PASS) {
            end_dpp_chirp_pass(eChirpPassEnd::COMPLETED, false);
        }
        break;
    case eEvent::FAILED:
        end_dpp_chirp_pass(eChirpPassEnd::FAILED, true);
        break;
    default:
        // NONE is filtered in the HAL before queueing; never reaches here.
        break;
    }
}

const char *DppEnrolleeChirpCampaign::dpp_chirp_state_name(eDppChirpState state)
{
    switch (state) {
    case eDppChirpState::IDLE:
        return "IDLE";
    case eDppChirpState::PASS:
        return "PASS";
    case eDppChirpState::PAUSE:
        return "PAUSE";
    case eDppChirpState::EXCHANGE:
        return "EXCHANGE";
    case eDppChirpState::WATCH:
        return "WATCH";
    case eDppChirpState::DONE:
        return "DONE";
    }
    return "UNKNOWN";
}

bool DppEnrolleeChirpCampaign::dpp_chirp_freq_safe(const std::string &sta_iface, uint32_t freq)
{
    auto band = eFreqType::FREQ_UNKNOWN;
    ChannelDfsMap channels;
    if (!m_host.chirp_radio(sta_iface, band, channels)) {
        return false;
    }
    return chirp_channel_safe(freq, band, channels);
}

void DppEnrolleeChirpCampaign::end_dpp_retry_cycle(const char *reason)
{
    auto &campaign = m_campaign;
    const auto now = m_now();
    const auto in  = [now](Clock::time_point t) {
        return std::chrono::duration_cast<std::chrono::seconds>(t - now).count();
    };
    std::string next;
    if (campaign.fallback_cycle) {
        // The next fallback after the next step plus jitter (jitter only lengthens it).
        std::uniform_int_distribution<int> jitter_dist(0, DPP_CHIRP_COOLDOWN_JITTER_SECONDS);
        fallback_timer_pass_failed(campaign.fallback, now, DPP_CHIRP_RETRY_COOLDOWN_SECONDS,
                                   std::chrono::seconds(jitter_dist(m_dpp_jitter_rng)));
        next = "schedule";
    } else if (!campaign.targets.empty()) {
        // Back off every target of the cycle; a rising edge clears a backoff.
        for (const auto &cycle_target : campaign.targets) {
            auto &target = m_dpp_cce_targets[cycle_target.iface];
            cce_target_failed(target, now, DPP_CHIRP_TARGET_BACKOFF_SECONDS);
            next += next.empty() ? "cce target backoff " : ",";
            next += cycle_target.iface + " " + std::to_string(in(target.next_allowed)) + " s";
        }
    }
    // Fast rounds again; scans resume at once.
    watch_cadence_boost(campaign.cadence, now,
                        std::chrono::seconds(DPP_CHIRP_WATCH_FAST_WINDOW_SECONDS));
    LOG(INFO) << "DPP auto-chirp WATCH reason=" << reason << " ended=" << next
              << ", next fallback in " << in(campaign.fallback.due) << " s";
    campaign.state          = eDppChirpState::WATCH;
    campaign.deadline       = now;
    campaign.passes         = 0;
    campaign.fallback_cycle = false;
    campaign.targets.clear();
    campaign.hold_until     = {};
    campaign.start_failures = 0;
    campaign.retry_iface.clear();
    campaign.cycle_ifaces.clear();
    campaign.iteration_ifaces.clear();
    // The cycle replaced the WATCH scans: the next round starts a fresh scan and reads it
    // after the scan time.
    campaign.watch_scanning   = false;
    campaign.watch_scans      = {};
    campaign.watch_early_read = false;
    campaign.decide_by        = {};
    campaign.watch_scan_read.clear();
}

std::vector<DppEnrolleeChirpCampaign::sDppChirpCandidate>
DppEnrolleeChirpCampaign::dpp_chirp_candidates(Clock::time_point now)
{
    // Only IDs registered in the current HAL attachment and not awaiting validation.
    std::vector<sDppChirpCandidate> candidates;
    std::vector<eFreqType> bands;
    for (const auto &info : m_host.chirp_bstas()) {
        if (info.iface.empty()) {
            continue;
        }
        const auto *bootstrap = m_host.main_bootstrap(info.iface);
        if (!bootstrap || !bootstrap->id || bootstrap->validation_required ||
            bootstrap->generation != info.generation) {
            continue;
        }
        // The EndPoint writes of the HAL attach are still settling in pWHM.
        if (now < info.not_before) {
            continue;
        }
        sDppChirpCandidate candidate;
        candidate.iface      = info.iface;
        candidate.generation = info.generation;
        candidate.bootstrap  = bootstrap;
        if (m_host.chirp_radio(info.iface, candidate.band, candidate.channels)) {
            auto safe    = chirp_safe_channels_string(candidate.channels);
            auto &logged = m_dpp_chirp_safe_logged[info.iface];
            if (logged != safe) {
                LOG(INFO) << "DPP chirp-safe channels iface=" << info.iface << " band="
                          << beerocks::utils::convert_frequency_type_to_string(candidate.band)
                          << " chan=" << safe;
                logged = std::move(safe);
            }
        }
        bands.push_back(candidate.band);
        candidates.push_back(std::move(candidate));
    }
    // Preferred backhaul band first, then 5 GHz, 2.4 GHz, 6 GHz.
    const auto order = chirp_band_order(bands, m_host.preferred_band());
    std::vector<sDppChirpCandidate> ordered;
    for (const auto index : order) {
        ordered.push_back(candidates[index]);
    }
    return ordered;
}

std::vector<DppEnrolleeChirpCampaign::sDppSettlingRadio>
DppEnrolleeChirpCampaign::dpp_settling_radios(Clock::time_point now)
{
    std::vector<sDppSettlingRadio> settling;
    for (const auto &info : m_host.chirp_bstas()) {
        if (info.iface.empty() || !info.generation || now >= info.not_before) {
            continue;
        }
        sDppSettlingRadio radio;
        radio.iface      = info.iface;
        radio.not_before = info.not_before;
        settling.push_back(std::move(radio));
    }
    return settling;
}

bool DppEnrolleeChirpCampaign::dpp_watch_target_wait(
    const std::vector<sDppChirpCandidate> &candidates, Clock::time_point now,
    Clock::time_point &wake)
{
    auto &campaign = m_campaign;
    std::vector<sWatchRadio> radios;
    for (const auto &candidate : candidates) {
        const auto it = campaign.watch_scan_read.find(candidate.iface);
        sWatchRadio radio;
        radio.iface = candidate.iface;
        radio.scan_read =
            it != campaign.watch_scan_read.end() && it->second == candidate.generation;
        radios.push_back(std::move(radio));
    }
    // A settling bSTA has no read yet: the round at the end of its settle time scans it.
    auto settle_end = Clock::time_point::max();
    for (const auto &settling : dpp_settling_radios(now)) {
        sWatchRadio radio;
        radio.iface    = settling.iface;
        radio.settling = true;
        radios.push_back(std::move(radio));
        settle_end = std::min(settle_end, settling.not_before);
    }
    auto decide_by = campaign.decide_by;
    if (decide_by == Clock::time_point{}) {
        // First wait: one EndPoint settle plus one first scan read.
        decide_by = now + std::chrono::seconds(DPP_CHIRP_WATCH_DECIDE_MAX_SECONDS);
    }
    const auto decision = watch_decide(radios, now, decide_by);
    if (decision == eWatchDecide::DECIDE) {
        return false;
    }
    campaign.decide_by = decide_by;
    wake               = std::min(decide_by, settle_end);
    const auto until   = std::chrono::duration_cast<std::chrono::seconds>(decide_by - now);
    LOG(DEBUG) << "DPP auto-chirp WATCH decide wait ifaces=" << watch_unread(radios)
               << " until=" << until.count() << " s";
    return true;
}

sCceTarget DppEnrolleeChirpCampaign::read_dpp_cce_target(const sDppChirpCandidate &candidate,
                                                         Clock::time_point now)
{
    // Reads the results pWHM already holds; starts no scan.
    std::vector<bwl::sScanResult> results;
    m_host.read_scan_results(candidate.iface, results);
    std::vector<sCceScanEntry> entries;
    for (const auto &result : results) {
        if (!result.dpp_cce_known) {
            continue; // no CCE metadata
        }
        sCceScanEntry entry;
        entry.bssid       = tlvf::mac_to_string(result.bssid);
        entry.channel     = result.channel;
        entry.band        = result.freq_type;
        entry.cce_known   = true;
        entry.cce_present = result.dpp_cce_present;
        entry.seen_ms_ago = result.seen_ms_ago;
        entry.rssi_known  = scan_rssi_known(result.rssi);
        entry.rssi        = result.rssi;
        entries.push_back(std::move(entry));
    }
    return cce_target_update(
        m_dpp_cce_targets[candidate.iface], entries, candidate.band, candidate.channels, now,
        std::chrono::seconds(DPP_CHIRP_CCE_FRESH_SECONDS), DPP_CHIRP_TARGET_MAX_FREQS);
}

void DppEnrolleeChirpCampaign::handle_cce_scan_done(const std::string &iface, bool ok)
{
    auto &campaign = m_campaign;
    // Read early only in WATCH, once every scan the round started has ended.
    const bool all_done = watch_scan_done(campaign.watch_scans, iface);
    const bool read_now = all_done && campaign.state == eDppChirpState::WATCH;
    LOG(DEBUG) << "DPP auto-chirp CCE scan done iface=" << iface << " ok=" << ok
               << " read=" << (read_now ? "now" : "wait");
    if (!read_now) {
        return;
    }
    campaign.watch_early_read = true;
    campaign.deadline         = m_now();
}

void DppEnrolleeChirpCampaign::run_dpp_watch_round(
    const std::vector<sDppChirpCandidate> &candidates, Clock::time_point now)
{
    auto &campaign         = m_campaign;
    const auto fast_window = std::chrono::seconds(DPP_CHIRP_WATCH_FAST_WINDOW_SECONDS);
    // Set by handle_cce_scan_done(): this round only reads, see below.
    const bool early_read     = campaign.watch_early_read;
    campaign.watch_early_read = false;
    std::vector<const sDppChirpCandidate *> eligible;
    // The CCE target read of each candidate, band order.
    std::vector<sCceTarget> reads;
    bool any_cce = false; // a usable CCE, ready or backed off: no fallback
    for (const auto &candidate : candidates) {
        auto read_target = read_dpp_cce_target(candidate, now);
        // A read after a CCE scan WATCH requested on this bSTA.
        if (campaign.watch_scans.requested.count(candidate.iface)) {
            campaign.watch_scan_read[candidate.iface] = candidate.generation;
        }
        if (read_target.reason == eCceTargetReason::RISING) {
            watch_cadence_boost(campaign.cadence, now, fast_window);
        }
        eligible.push_back(&candidate);
        any_cce = any_cce || read_target.reason != eCceTargetReason::NONE;
        reads.push_back(std::move(read_target));
    }
    // Every ready target joins the cycle, ranked by its scan data (band order last).
    auto ranked = cce_target_order(reads);
    // A ready target waits for a CCE scan read of every radio (bounded), so the band order
    // compares them all. A wait implies a CCE, so no fallback either.
    auto decide_wake = Clock::time_point::max();
    if (ranked.empty()) {
        campaign.decide_by = {}; // nothing waits: the next wait starts a new bound
    } else if (dpp_watch_target_wait(candidates, now, decide_wake)) {
        ranked.clear();
    }
    const bool fallback_due = ranked.empty() && !any_cce && !eligible.empty() &&
                              fallback_timer_due(campaign.fallback, now);
    watch_round_record(m_dpp_watch_stats, eligible.size());
    LOG(DEBUG) << "DPP auto-chirp WATCH round radios=" << candidates.size()
               << " eligible=" << eligible.size() << " fresh=" << (any_cce ? 1 : 0)
               << " rounds=" << m_dpp_watch_stats.rounds
               << " no_eligible=" << m_dpp_watch_stats.no_eligible;
    if (!ranked.empty() || fallback_due) {
        // One cycle of the existing chirp: CCE targets chirp on their bSTAs in rank order, a
        // fallback on the band order.
        campaign.fallback_cycle    = ranked.empty();
        campaign.answered_restarts = 0;
        campaign.targets.clear();
        for (size_t rank = 0; rank < ranked.size(); ++rank) {
            const auto &target = reads[ranked[rank]];
            const auto &iface  = candidates[ranked[rank]].iface;
            campaign.targets.push_back({iface, target.freqs});
            const auto &rssi = target.rssi_known ? std::to_string(target.best_rssi) : "unknown";
            LOG(INFO) << "DPP auto-chirp RETRY target=" << rank + 1 << "/" << ranked.size()
                      << " iface=" << iface << " reason=" << to_string(target.reason)
                      << " freqs=" << freqs_string(target.freqs) << " dropped=" << target.dropped
                      << " bssids=" << target.bssids << " rssi=" << rssi
                      << " unsafe=" << target.unsafe;
        }
        if (!ranked.empty()) {
            const auto &first = campaign.targets.front().iface;
            LOG(INFO) << "DPP auto-chirp RETRY trigger=cce iface=" << first
                      << " targets=" << campaign.targets.size();
        } else {
            LOG(INFO) << "DPP auto-chirp RETRY trigger=schedule fallback="
                      << campaign.fallback.failed + 1;
        }
        campaign.state          = eDppChirpState::PAUSE;
        campaign.passes         = 0;
        campaign.retry_iface    = ranked.empty() ? "" : campaign.targets.front().iface;
        campaign.start_failures = 0;
        campaign.cycle_ifaces.clear();
        campaign.iteration_ifaces.clear();
        campaign.deadline   = now;
        campaign.hold_until = now + std::chrono::seconds(DPP_CHIRP_HOLD_GRACE_SECONDS);
        // A running cycle drops the pending WATCH scans; PAUSE holds with hold_until.
        campaign.watch_scanning = false;
        campaign.watch_scans    = {};
        campaign.decide_by      = {};
        campaign.watch_scan_read.clear();
        return;
    }
    if (early_read) {
        // Read at scan done: no new scan, same next round and watch_scanning, so the scan
        // cadence and the WAIT_WPS hold do not change; a waiting target may wake earlier.
        campaign.deadline = std::max(now, std::min(campaign.watch_next_round, decide_wake));
        const auto wait   = campaign.deadline - now;
        LOG(DEBUG) << "DPP auto-chirp WATCH early read at scan done, next round in "
                   << std::chrono::duration_cast<std::chrono::seconds>(wait).count() << " s";
        return;
    }
    // No cycle: ask for a scan on each eligible bSTA, read next round.
    const bool scan_pending = campaign.watch_scanning; // this round read a scan of the last one
    campaign.watch_scanning = false;
    campaign.watch_scans    = {};
    for (const auto candidate : eligible) {
        const bool started      = m_host.request_cce_scan(candidate->iface);
        campaign.watch_scanning = campaign.watch_scanning || started;
        watch_round_record_request(m_dpp_watch_stats, candidate->iface, started);
        if (started) {
            campaign.watch_scans.requested.insert(candidate->iface);
        } else {
            LOG(DEBUG) << "DPP auto-chirp WATCH scan not started iface=" << candidate->iface;
        }
    }
    // Fast or slow rounds, a first scan read after the scan time; wake up for a due
    // fallback.
    const auto next_read =
        watch_next_read(scan_pending, campaign.watch_scanning,
                        watch_interval(campaign.cadence, now,
                                       std::chrono::seconds(DPP_CHIRP_WATCH_INTERVAL_SECONDS),
                                       std::chrono::seconds(DPP_CHIRP_WATCH_SLOW_INTERVAL_SECONDS)),
                        std::chrono::seconds(DPP_CHIRP_WATCH_FIRST_READ_SECONDS));
    campaign.deadline = now + next_read;
    if (campaign.fallback.armed && campaign.fallback.due > now) {
        campaign.deadline = std::min(campaign.deadline, campaign.fallback.due);
    }
    // A waiting target wakes at its bound or when a settling bSTA becomes a candidate.
    campaign.deadline         = std::min(campaign.deadline, decide_wake);
    campaign.watch_next_round = campaign.deadline;
    // Cumulative CCE scan requests per bSTA as iface:started/sent.
    LOG(DEBUG) << "DPP auto-chirp WATCH scan requests "
               << watch_round_requests_string(m_dpp_watch_stats)
               << " next_read=" << next_read.count() << " s";
}

} // namespace dpp_enrollee
} // namespace beerocks
