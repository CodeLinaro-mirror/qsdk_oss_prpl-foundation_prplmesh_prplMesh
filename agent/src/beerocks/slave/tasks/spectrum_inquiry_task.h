#ifndef _SPECTRUM_INQUIRY_TASK_H_
#define _SPECTRUM_INQUIRY_TASK_H_

#include "../agent_db.h"
#include "task.h"
#include <beerocks/tlvf/beerocks_message_backhaul.h>
#include <memory>
#include <tlvf/CmduMessageTx.h>
#include <tlvf/wfa_map/tlvAvailableSpectrumInquiryRequest.h>
#include <tlvf/wfa_map/tlvAvailableSpectrumInquiryResponse.h>
#include <vector>

namespace beerocks {

class BackhaulManager;

/**
 * @brief Agent task that reports AFC Available Spectrum Inquiry data to the controller.
 *
 * Handles the AFC update notifications forwarded by the AP manager, caches the inquiry
 * payloads and the per-radio AFC platform data in AgentDB, and sends the
 * AVAILABLE_SPECTRUM_INQUIRY_MESSAGE to the controller, immediately when the agent is
 * onboarded and again each time it (re)onboards.
 */
class SpectrumInquiryTask : public Task {

public:
    /**
     * @brief Construct a new Spectrum Inquiry Task.
     *
     * @param[in] btl_ctx Backhaul manager used to send CMDUs to the controller.
     * @param[in] cmdu_tx Shared CMDU buffer used to build outgoing messages.
     */
    SpectrumInquiryTask(BackhaulManager &btl_ctx, ieee1905_1::CmduMessageTx &cmdu_tx);

    /**
     * @brief Re-send the last Available Spectrum Inquiry each time the agent onboards.
     *
     * The agent is onboarded once AP autoconfiguration is completed and the controller is
     * known. Only a change of the onboarding state is acted upon: on the transition to
     * onboarded, if inquiry payloads are cached, the AFC Channel Preference state of every
     * radio with valid AFC platform data is rebuilt and the inquiry is re-sent for those
     * radios.
     */
    void work() override;

    /**
     * @brief Handle a CMDU dispatched to this task.
     *
     * Only the vendor-specific ACTION_BACKHAUL_AFC_UPDATE_NOTIFICATION is handled, by calling
     * handle_afc_update_notification() for the radio in the action header.
     *
     * @param[in] cmdu_rx Received CMDU.
     * @param[in] iface_index Index of the interface the CMDU was received on (unused).
     * @param[in] dst_mac Destination MAC address (unused).
     * @param[in] src_mac Source MAC address (unused).
     * @param[in] fd File descriptor of the socket the CMDU was received on (unused).
     * @param[in] beerocks_header Beerocks message header (only on vendor-specific messages).
     * @return true if the message has been handled, otherwise false.
     */
    bool handle_cmdu(ieee1905_1::CmduMessageRx &cmdu_rx, uint32_t iface_index,
                     const sMacAddr &dst_mac, const sMacAddr &src_mac, int fd,
                     std::shared_ptr<beerocks_header> beerocks_header) override;

private:
    /**
     * @brief Handle ACTION_BACKHAUL_AFC_UPDATE_NOTIFICATION from the fronthaul/AP manager path.
     *
     * Stores AFC inquiry payloads and per-radio platform data forwarded by ap_manager, builds
     * optional inquiry Channel Preference state (reason 0xD) for the reporting radio, then sends
     * AVAILABLE_SPECTRUM_INQUIRY_MESSAGE (§8.2.5) for that radio.
     *
     * If the agent is not onboarded yet, the message is not sent; work() sends it once the
     * agent onboards.
     *
     * @param[in] notification AFC update notification carrying the inquiry request/response
     * payloads, grant status, regulatory applicability and PossibleChannels of the radio.
     * @param[in] radio_mac Radio UID (radio MAC address) the notification was sent for.
     * @return true on success (including when sending is deferred until onboarding), false if
     * the inquiry payloads are missing or the message could not be built or sent.
     */
    bool handle_afc_update_notification(
        beerocks_message::cACTION_BACKHAUL_AFC_UPDATE_NOTIFICATION &notification,
        const sMacAddr &radio_mac);

    /**
     * @brief Creates and sends the Available Spectrum Inquiry message to the controller.
     *
     * Builds the IEEE 1905.1 AVAILABLE_SPECTRUM_INQUIRY_MESSAGE (EasyMesh §17.1.67) with
     * Request/Response TLVs (§17.2.104 / §17.2.105) and optional Channel Preference TLVs.
     *
     * @param[in] radios Radios whose AFC Channel Preference TLV is included.
     * @return true if the message was successfully created and sent, false otherwise.
     */
    bool create_available_spectrum_inquiry_message(const std::vector<sMacAddr> &radios);

    /**
     * @brief Populate m_cmdu_tx with Required Request/Response TLVs and optional Preference TLVs.
     *
     * @param[in] radios Radios whose AFC Channel Preference TLV is included.
     * @return true if all required TLVs were added successfully.
     */
    bool prepare_available_spectrum_inquiry_message(const std::vector<sMacAddr> &radios);

    /**
     * @brief Fill Available Spectrum Inquiry Request TLV (§17.2.104) with opaque AFC request JSON.
     *
     * @param[in,out] request_tlv TLV already added to the CMDU.
     * @param[in] request_data Opaque AvailableSpectrumInquiryRequestMessage payload.
     * @return true on success.
     */
    bool add_available_spectrum_inquiry_request_tlv(
        const std::shared_ptr<wfa_map::tlvAvailableSpectrumInquiryRequest> &request_tlv,
        const std::string &request_data);

    /**
     * @brief Add Available Spectrum Inquiry Response TLV (§17.2.105) with opaque AFC response JSON.
     *
     * @param[in,out] cmdu_tx Outgoing CMDU.
     * @param[in] response_data Opaque AvailableSpectrumInquiryResponseMessage payload.
     * @return true on success.
     */
    bool add_available_spectrum_inquiry_response_tlv(ieee1905_1::CmduMessageTx &cmdu_tx,
                                                     const std::string &response_data);

    /**
     * @brief Optionally append Channel Preference TLVs (reason 0xD) for 6 GHz radios with AFC deltas.
     *
     * Per EasyMesh §8.2.5 / §17.1.67 these TLVs are optional; returning true with no TLV added
     * is valid when there is no channel delta to report.
     *
     * @param[in] radios Radios to add a Channel Preference TLV for.
     * @return true on success (including when no optional TLV is needed), false on encode failure.
     */
    bool add_afc_channel_preference_tlvs(const std::vector<sMacAddr> &radios);

    /** @brief Backhaul manager used to send CMDUs to the controller. */
    BackhaulManager &m_btl_ctx;
    /** @brief Shared CMDU buffer used to build outgoing messages. */
    ieee1905_1::CmduMessageTx &m_cmdu_tx;
    /** @brief Last onboarding state seen by work() (AP autoconfig done, controller known). */
    bool m_onboarded = false;
};

} // namespace beerocks

#endif // _SPECTRUM_INQUIRY_TASK_H_
