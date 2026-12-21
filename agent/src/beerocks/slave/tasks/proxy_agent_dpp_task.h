#ifndef _PROXY_AGENT_DPP_TASK_H_
#define _PROXY_AGENT_DPP_TASK_H_

#include "task.h"
#include <tlvf/CmduMessageTx.h>

namespace beerocks {

// Forward declaration for Agent context saving
class slave_thread;

class ProxyAgentDppTask : public Task {
public:
    /**
     * @brief Create the Proxy Agent DPP task.
     *
     * @param[in] btl_ctx Slave thread used to reach the ap_manager and the Controller.
     * @param[in] cmdu_tx CMDU transmit buffer shared with the slave thread.
     */
    ProxyAgentDppTask(slave_thread &btl_ctx, ieee1905_1::CmduMessageTx &cmdu_tx);

    /** @brief Destroy the task. */
    ~ProxyAgentDppTask() {}

    /**
     * @brief Handle DPP related CMDUs (DPP CCE Indication, Chirp Notification, Proxied Encap DPP).
     *
     * @param[in] cmdu_rx Received CMDU.
     * @param[in] iface_index Index of the interface the CMDU arrived on.
     * @param[in] dst_mac Destination MAC address of the CMDU.
     * @param[in] src_mac Source MAC address of the CMDU.
     * @param[in] fd File descriptor of the socket the CMDU arrived on.
     * @param[in] beerocks_header Beerocks header of the CMDU, if any.
     * @return true if the message was handled by this task, false otherwise.
     */
    bool handle_cmdu(ieee1905_1::CmduMessageRx &cmdu_rx, uint32_t iface_index,
                     const sMacAddr &dst_mac, const sMacAddr &src_mac, int fd,
                     std::shared_ptr<beerocks_header> beerocks_header) override;

private:
    slave_thread &m_btl_ctx;
    ieee1905_1::CmduMessageTx &m_cmdu_tx;

    /**
     * @brief Forward DPP CCE Indication to all local AP managers.
     *
     * Controller decides CCE advertise/withdraw; the Agent applies it on
     * fronthaul beacons via ap_manager / HAL.
     *
     * @param[in] cmdu_rx Received DPP CCE Indication CMDU.
     */
    void handle_dpp_cce_indication(ieee1905_1::CmduMessageRx &cmdu_rx);

    /**
     * @brief Send an Error Response with a Profile-2 Error Code TLV, Reason Code 0x0D
     * (EasyMesh 5.3.4), for a CCE ENABLE received while EnableDPPOnboarding=0.
     *
     * @param[in] mid Message ID of the DPP CCE Indication, for logging.
     */
    void send_dpp_onboarding_not_supported_error(uint16_t mid);
};
} // namespace beerocks

#endif // _PROXY_AGENT_DPP_TASK_H_
