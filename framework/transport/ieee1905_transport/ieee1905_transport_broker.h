/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef BROKER_SERVER_H
#define BROKER_SERVER_H

#include <bcl/beerocks_event_loop.h>

#include <mapf/transport/ieee1905_transport_messages.h>

#include <chrono>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace beerocks {
namespace transport {
namespace broker {

/**
 * @brief prplMesh internal message broker server.
 * 
 * Implements a broker server that is responsible for the internal communication
 * between the different prplMesh components (transport, controller, agent etc.)
 * 
 * The broker accepts connection over a SocketServer.
 * Once connected to the server, a client can subscribe to CMDU types.
 * Message filtering is implemented inside the server, so that clients receive only
 * the message types they are subscribed to.
 *
 * A message that a client doesn't read at once stays pending until the client reads it. A message
 * published meanwhile disconnects the client, unless it subscribed to
 * MessagesDroppedNotificationMessage. Then the message is dropped and the client gets a
 * notification of the dropped messages after the pending one.
 */
class BrokerServer {
public:
    /**
     * Time a client has to read a pending message. The client is disconnected on the next write
     * attempt after it.
     */
    static constexpr std::chrono::seconds pending_message_timeout{20};

    /**
     * @brief Transport messages (@see Message) handler function definition.
     *
     * Parameters to the event handler function are:
     * @param[in] msg Pointer to the message to handle.
     * @param[in] broker Reference to the BrokerServer instance.
     * 
     * @returns true on success or false otherwise
     */
    using MessageHandler =
        std::function<bool(std::unique_ptr<messages::Message> &msg, BrokerServer &broker)>;

    /**
     * Constructor.
     * 
     * @param [in] server_socket Server socket listening for incoming connections.
     * @param [in] Application event loop.
     */
    BrokerServer(std::shared_ptr<SocketServer> server_socket,
                 std::shared_ptr<EventLoop> event_loop);

    /**
     * Destructor.
     */
    virtual ~BrokerServer() = default;

    /**
     * @brief Start the Broker's server socket.
     */
    bool start();

    /**
     * @brief Stop the Broker's server socket.
     */
    bool stop();

    /**
     * @brief Publishes the message with the broker subscribers.
     * Sends the message to all the clients that subscribed for the type of the message.
     * 
     * @param [in] msg Reference to the message to publish.
     * 
     * @returns true on success or false otherwise.
     */
    virtual bool publish(const messages::Message &msg);

    /**
     * @brief Register a handler function for internal (non-CMDU) messages
     * 
     * The registered handler will be called for processing non-CMDU messages,
     * with the exception of the Subscribe/Unsubscribe messages that will be
     * processed internally by the broker.
     * 
     * @param [in] handler Handler function.
     */
    virtual void register_internal_message_handler(const MessageHandler &handler);

    /**
     * @brief Register a handler function for external (CMDU_TX/CMDU_RX) messages
     * 
     * The registered handler will be called for processing CMDU messages.
     * 
     * @param [in] handler Handler function.
     */
    virtual void register_external_message_handler(const MessageHandler &handler);

protected:
    /**
     * @brief Handle incoming message.
     * 
     * @param [in] sd The socket interface on which the incoming data event originated.
     * 
     * @param [out] fatal_error Set to true when framing or socket failure makes it unsafe to keep
     *                         reading from this connection.
     *
     * @return true on success or when waiting for more data, and false otherwise.
     */
    virtual bool handle_msg(std::shared_ptr<Socket> sd, bool *fatal_error = nullptr);

    /**
     * Time a client has to read a pending message (@see pending_message_timeout).
     */
    std::chrono::steady_clock::duration m_pending_message_timeout = pending_message_timeout;

private:
    /**
     * @brief Handle broker subscribe/unsubscribe messages.
     * 
     * @param [in] sd The socket interface on which the incoming data event originated.
     * @param [in] msg The internal SubscribeMessage message.
     * 
     * @return true on success and false otherwise.
     */
    bool handle_subscribe(std::shared_ptr<Socket> sd, const messages::SubscribeMessage &msg);

    /**
     * @brief Handler method to accept incoming socket connections.
     * 
     * @return true on success and false otherwise.
     */
    bool socket_connected();

    /**
     * @brief Handler method for socket disconnections.
     * 
     * @param [in] sd The socket interface on which the disconnection event originated.
     * 
     * @return true on success and false otherwise.
     */
    bool socket_disconnected(std::shared_ptr<Socket> sd);

    /**
     * @brief Forget a client and shut its socket down.
     *
     * @param [in] sd Socket of the client.
     */
    void disconnect(const std::shared_ptr<Socket> &sd);

    /**
     * @brief Register the event handlers of a client socket.
     *
     * @param [in] sd Socket of the client.
     * @param [in] write_pending Also handle the socket becoming writable.
     *
     * @return true on success and false otherwise.
     */
    bool register_socket_handlers(const std::shared_ptr<Socket> &sd, bool write_pending);

    /**
     * @brief Write a message to a client that has no pending message.
     *
     * Writes as much as the socket takes without blocking and keeps the rest pending.
     *
     * @param [in] sd Socket of the client.
     * @param [in] msg Message to write.
     *
     * @return false if the client has to be disconnected.
     */
    bool send_message(const std::shared_ptr<Socket> &sd, const messages::Message &msg);

    /**
     * @brief Continue writing the pending message of a client.
     *
     * Once the pending message is written, sends the notification of the messages dropped
     * meanwhile.
     *
     * @param [in] sd Socket of the client.
     *
     * @return false if the client has to be disconnected.
     */
    bool flush_pending_message(const std::shared_ptr<Socket> &sd);

    /**
     * Unsent part of a message to a client and the messages dropped meanwhile.
     */
    struct sPendingMessage {
        std::vector<uint8_t> data;                      ///< Bytes not written yet.
        std::chrono::steady_clock::time_point deadline; ///< Time to disconnect the client.
        std::vector<messages::MessagesDroppedNotificationMessage::DroppedMessage>
            dropped;                        ///< Dropped messages, without repeats.
        bool dropped_overflow      = false; ///< More messages of the listed types dropped.
        bool dropped_unlisted_type = false; ///< A message of a type not listed dropped.
    };

private:
    /**
     * Shared pointer to the broker server socket.
     */
    std::shared_ptr<SocketServer> m_server_socket;

    /**
     * Application event loop to use by the broker to wait for I/O events.
     */
    std::shared_ptr<EventLoop> m_event_loop;

    /**
     * Map for storing Socket->CMDU Type subscriptions.
     */
    std::unordered_map<std::shared_ptr<Socket>, std::unordered_set<uint32_t>> m_soc_to_type;

    /**
     * Map for storing CMDU Type->Socket subscriptions.
     */
    std::unordered_map<uint32_t, std::unordered_set<std::shared_ptr<Socket>>> m_type_to_soc;

    /**
     * Partially received message state for each connected socket.
     */
    std::unordered_map<std::shared_ptr<Socket>, messages::Message::ReadState> m_read_states;

    /**
     * Pending message of each client that hasn't read it yet.
     */
    std::unordered_map<std::shared_ptr<Socket>, sPendingMessage> m_pending_messages;

    /**
     * Clients that subscribed to MessagesDroppedNotificationMessage, until they disconnect.
     */
    std::unordered_set<std::shared_ptr<Socket>> m_dropped_notification_subscribers;

    /**
     * Handler for internal (non-CMDU) messages.
     */
    MessageHandler m_internal_message_handler = nullptr;

    /**
     * Handler for external (CMDU) messages.
     */
    MessageHandler m_external_message_handler = nullptr;
};

} // namespace broker
} // namespace transport
} // namespace beerocks

#endif // BROKER_SERVER_H
