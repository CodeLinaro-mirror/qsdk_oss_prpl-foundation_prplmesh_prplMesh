#ifndef _PROXY_AGENT_DPP_TASK_H_
#define _PROXY_AGENT_DPP_TASK_H_

#include "task.h"
#include <bcl/network/sockets_impl.h>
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
    int active_onboarding_ap_manager_fd = beerocks::net::FileDescriptor::invalid_descriptor;

    /**
     * @brief Handle a DPP CCE Indication message by forwarding it to the ap_manager of every
     * radio.
     *
     * @param[in] cmdu_rx Received CMDU.
     */
    void handle_dpp_cce_indication(ieee1905_1::CmduMessageRx &cmdu_rx);

    /**
     * @brief Handle a Chirp Notification message received from the ap_manager and forward it
     * to the Controller.
     *
     * Chirp Notifications received over 1905 (src_mac not zero) are dropped, so that a
     * Controller notification (e.g. Hash Validity=0) is not bounced back to the Controller.
     *
     * @param[in] src_mac Sender AL MAC, ZERO_MAC when the CMDU comes from the ap_manager.
     * @param[in] cmdu_rx Received CMDU, must contain a DPP Chirp Value TLV.
     */
    void handle_chirp_notification(const sMacAddr &src_mac, ieee1905_1::CmduMessageRx &cmdu_rx);

    /**
     * @brief Handle a Proxied Encap DPP message.
     *
     * @param[in] fd File descriptor of the socket the message arrived on.
     * @param[in] src_mac Source MAC address of the message (Controller bridge MAC or Agent).
     * @param[in] cmdu_rx Received CMDU, must contain a 1905 Encap DPP TLV.
     */
    void handle_proxied_encap_dpp(int fd, const sMacAddr &src_mac,
                                  ieee1905_1::CmduMessageRx &cmdu_rx);
};
} // namespace beerocks

#endif // _PROXY_AGENT_DPP_TASK_H_
