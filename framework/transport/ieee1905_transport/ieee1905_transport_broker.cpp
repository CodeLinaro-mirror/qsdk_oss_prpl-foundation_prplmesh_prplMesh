/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "ieee1905_transport_broker.h"

#include <beerocks/tlvf/beerocks_message.h>
#include <tlvf/ieee_1905_1/tlvVendorSpecific.h>

// System
#include <algorithm>
#include <cerrno>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <utility>

#include <easylogging++.h>

namespace beerocks {
namespace transport {
namespace broker {

//////////////////////////////////////////////////////////////////////////////
/////////////////////////// Local Module Functions ///////////////////////////
//////////////////////////////////////////////////////////////////////////////

static bool is_restricted_type(uint32_t type)
{
    // TODO: Until VS message filtering is implemented (based on action and action_op)
    //       assume there are no restricted types. After the implementation,
    //       subscribing to BROKER specific message should be restricted.

    return false;
}

/**
 * @brief Write as much of the buffers as the socket takes now, without blocking.
 *
 * @param [in] fd Socket to write to.
 * @param [in] iov Buffers to write.
 * @param [in] iov_count Number of buffers.
 *
 * @return Number of bytes written, or -1 on error.
 */
static ssize_t write_available(int fd, iovec *iov, size_t iov_count)
{
    msghdr msg{};
    msg.msg_iov    = iov;
    msg.msg_iovlen = iov_count;

    ssize_t written;
    do {
        written = sendmsg(fd, &msg, MSG_DONTWAIT | MSG_NOSIGNAL);
    } while (written < 0 && errno == EINTR);

    if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        return 0;
    }

    LOG_IF(written < 0, ERROR) << "Failed writing to FD (" << fd << "): " << strerror(errno);
    return written;
}

//////////////////////////////////////////////////////////////////////////////
/////////////////////////// Broker Implementation ////////////////////////////
//////////////////////////////////////////////////////////////////////////////

constexpr std::chrono::seconds BrokerServer::pending_message_timeout;

BrokerServer::BrokerServer(std::shared_ptr<SocketServer> server_socket,
                           std::shared_ptr<EventLoop> event_loop)
    : m_server_socket(server_socket), m_event_loop(event_loop)
{
    LOG_IF(!m_server_socket, FATAL) << "Server socket is a null pointer!";
    LOG_IF(!m_event_loop, FATAL) << "Event loop is a null pointer!";

    // Check for errors
    LOG_IF(!m_server_socket->getError().empty(), FATAL)
        << "Failed opening server socket: " << m_server_socket
        << " [ERROR: " << m_server_socket->getError() << "]";
}

bool BrokerServer::start()
{
    EventLoop::EventHandlers handlers{
        // Handlers name
        .name = "BrokerServer Socket",

        // Accept incoming connections
        .on_read =
            [&](int fd, EventLoop &loop) {
                // Handle connections to one of the server sockets
                if (!socket_connected()) {
                    // NOTE: Do NOT stop the broker on connection errors...
                }

                return true;
            },

        // Not implemented
        .on_write = nullptr,

        // Fail on server socket disconnections or errors
        .on_disconnect =
            [&](int fd, EventLoop &loop) {
                LOG(ERROR) << "Broker socket disconnected!";
                return false;
            },
        .on_error =
            [&](int fd, EventLoop &loop) {
                LOG(ERROR) << "Broker socket error!";
                return false;
            },
    };

    if (!m_event_loop->register_handlers(m_server_socket->getSocketFd(), handlers)) {
        LOG(ERROR) << "Failed adding the broker server socket into the poll";
        return false;
    }

    return true;
}

bool BrokerServer::stop() { return m_event_loop->remove_handlers(m_server_socket->getSocketFd()); }

bool BrokerServer::publish(const messages::Message &msg)
{
    messages::SubscribeMessage::MsgType msg_opcode;
    sMacAddr src = {};

    switch (messages::Type(msg.type())) {
    // External message
    case messages::Type::CmduRxMessage: {
        auto &cmdu_msg  = dynamic_cast<const messages::CmduRxMessage &>(msg);
        msg_opcode.bits = {.internal        = 0, // external message
                           .vendor_specific = 0,
                           .reserved        = 0,
                           .type            = cmdu_msg.metadata()->msg_type};
        std::copy_n(cmdu_msg.metadata()->src, sizeof(src.oct), src.oct);
    } break;
    // Internal messages
    default: {
        msg_opcode.bits = {.internal        = 1, // internal message
                           .vendor_specific = 0,
                           .reserved        = 0,
                           .type            = uint16_t(msg.type())};
    }
    }

    // Get the list of subscribers
    auto types_set_it = m_type_to_soc.find(msg_opcode.value);
    if (types_set_it == m_type_to_soc.end()) {
        LOG(DEBUG) << "No subscribers for message (internal = " << msg_opcode.bits.internal
                   << ", type = " << std::hex << msg_opcode.bits.type << ")" << std::dec
                   << " with length: " << msg.header().len;

        return true;
    }

    // Only the last frame is written, so it has to hold the whole message
    if (msg.header().len != msg.frame().len()) {
        LOG(ERROR) << "Message with type " << msg.type() << " has more than one frame";
        return false;
    }

    // Send the message to subscribed FDs. Disconnecting a subscriber changes the subscriptions, so
    // do it after the loop.
    std::vector<std::shared_ptr<Socket>> failed_sockets;
    for (auto soc : types_set_it->second) {
        LOG(DEBUG) << "Sending message with type (0x" << std::hex << msg_opcode.value << std::dec
                   << ") to FD (" << soc->getSocketFd() << ")";

        if (!flush_pending_message(soc)) {
            failed_sockets.push_back(std::move(soc));
            continue;
        }

        auto pending_it = m_pending_messages.find(soc);
        if (pending_it == m_pending_messages.end()) {
            if (!send_message(soc, msg)) {
                LOG(ERROR) << "Failed sending message with type (0x" << std::hex << msg_opcode.value
                           << std::dec << ") to FD (" << soc->getSocketFd() << ")";
                failed_sockets.push_back(std::move(soc));
            }
            continue;
        }

        // The previous message is still pending, so this one can only be dropped
        if (m_dropped_notification_subscribers.find(soc) ==
            m_dropped_notification_subscribers.end()) {
            LOG(ERROR) << "FD (" << soc->getSocketFd()
                       << ") hasn't read its pending message, can't send message with type (0x"
                       << std::hex << msg_opcode.value << std::dec << ")";
            failed_sockets.push_back(std::move(soc));
            continue;
        }

        LOG(WARNING) << "Dropping message with type (0x" << std::hex << msg_opcode.value << std::dec
                     << ") from " << src << " for FD (" << soc->getSocketFd() << ")";

        auto &pending = pending_it->second;
        if (std::any_of(pending.dropped.begin(), pending.dropped.end(), [&](const auto &entry) {
                return entry.type.value == msg_opcode.value && entry.src == src;
            })) {
            continue;
        }
        if (pending.dropped.size() <
            messages::MessagesDroppedNotificationMessage::MAX_DROPPED_MESSAGES) {
            pending.dropped.push_back({msg_opcode, src});
        } else if (std::any_of(
                       pending.dropped.begin(), pending.dropped.end(),
                       [&](const auto &entry) { return entry.type.value == msg_opcode.value; })) {
            pending.dropped_overflow = true;
        } else {
            pending.dropped_unlisted_type = true;
        }
    }

    for (auto &soc : failed_sockets) {
        LOG(WARNING) << "Disconnecting FD (" << soc->getSocketFd()
                     << ") after transport write failure";
        disconnect(soc);
    }

    // A failed subscriber has been isolated. Publishing to it must not prevent the caller from
    // forwarding the same CMDU to its other destinations.
    return true;
}

void BrokerServer::register_internal_message_handler(const MessageHandler &handler)
{
    LOG_IF(m_internal_message_handler, WARNING) << "Overriding previously registered handler";
    m_internal_message_handler = handler;
}

void BrokerServer::register_external_message_handler(const MessageHandler &handler)
{
    LOG_IF(m_internal_message_handler, WARNING) << "Overriding previously registered handler";
    m_external_message_handler = handler;
}

bool BrokerServer::handle_msg(std::shared_ptr<Socket> sd, bool *fatal_error)
{
    if (fatal_error) {
        *fatal_error = false;
    }

    auto &read_state = m_read_states[sd];

    // Read and parse the message
    messages::Message::ReadStatus read_status;
    auto message = messages::read_transport_message(*sd, read_state, read_status);
    if (!message) {
        if (fatal_error) {
            *fatal_error = read_status == messages::Message::ReadStatus::Error;
        }
        return read_status == messages::Message::ReadStatus::Incomplete;
    }

    // Handle the specific message
    switch (messages::Type(message->type())) {
    // Broker Subscribe/Unsubscribe
    case messages::Type::SubscribeMessage: {
        auto msg_ptr = dynamic_cast<messages::SubscribeMessage *>(message.get());
        return handle_subscribe(sd, *msg_ptr);
    }
    // Outgoing CMDU messages
    case messages::Type::CmduTxMessage: {
        LOG(DEBUG) << "Processing external message from FD: " << sd->getSocketFd();
        if (!m_external_message_handler) {
            LOG(ERROR) << "External message handler not registered!";
            return false;
        }

        return m_external_message_handler(message, *this);
    }
    // Internal messages
    default: {
        LOG(DEBUG) << "Processing internal message from FD: " << sd->getSocketFd();
        if (!m_internal_message_handler) {
            LOG(ERROR) << "Internal message handler not registered!";
            return false;
        }

        return m_internal_message_handler(message, *this);
    }
    }
}

bool BrokerServer::handle_subscribe(std::shared_ptr<Socket> sd,
                                    const messages::SubscribeMessage &msg)
{
    // Validate the message type
    if (msg.metadata()->type == messages::SubscribeMessage::ReqType::INVALID) {
        LOG(ERROR) << "Invalid subscribe message type!";
        return false;
    }

    // Make sure there's at least one message type
    if (msg.metadata()->msg_types_count == 0) {
        LOG(ERROR) << "Subscribe message does not contain any types!";
        return false;
    }

    // The message has room for MAX_SUBSCRIBE_TYPES types only
    if (msg.metadata()->msg_types_count > messages::SubscribeMessage::MAX_SUBSCRIBE_TYPES) {
        LOG(ERROR) << "Subscribe message contains too many types: "
                   << int(msg.metadata()->msg_types_count);
        return false;
    }

    // Iterate over the message types and subscribe/unsubscribe
    bool subscribe = msg.metadata()->type == messages::SubscribeMessage::ReqType::SUBSCRIBE;
    std::stringstream log_types;
    for (auto i = 0; i < msg.metadata()->msg_types_count; ++i) {
        auto msg_type = msg.metadata()->msg_types[i];

        // Skip restricted types
        if (is_restricted_type(msg_type.value)) {
            LOG(WARNING) << "FD (" << sd->getSocketFd()
                         << ") attempt subscribing to forbidden type " << msg_type.value;

            continue;
        }

        // Add to the list of requested types
        log_types << "0x" << std::hex << msg_type.value << " ";

        // Subscribe
        if (subscribe) {
            // Add the type to the list of this Socket subscriptions
            m_soc_to_type[sd].insert(msg_type.value);

            // Add the Socket to the list of this type subscriptions
            m_type_to_soc[msg_type.value].insert(sd);

            // Dropped-message notifications stay enabled until the client disconnects
            if (msg_type.bits.internal &&
                msg_type.bits.type ==
                    uint32_t(messages::Type::MessagesDroppedNotificationMessage)) {
                m_dropped_notification_subscribers.insert(sd);
            }

            // Unsubscribe
        } else {
            // Delete the type from the list of this Socket subscriptions
            m_soc_to_type[sd].erase(msg_type.value);

            // Add the Socket from the list of this type subscriptions
            m_type_to_soc[msg_type.value].erase(sd);
        }
    }

    LOG(INFO) << "FD (" << sd->getSocketFd() << ") "
              << std::string(subscribe ? "subscribed to" : "unsubscribed from")
              << " the following types: " << log_types.str();

    LOG(DEBUG) << "FD (" << sd->getSocketFd() << ") subscriptions: " << std::hex
               << m_soc_to_type[sd] << std::dec;

    return true;
}

bool BrokerServer::socket_connected()
{
    // Accept the connection
    auto new_socket = std::shared_ptr<Socket>(m_server_socket->acceptConnections());

    // Check for errors
    const auto error_msg = m_server_socket->getError();
    if ((!new_socket) || (!error_msg.empty())) {
        LOG(ERROR) << "Socket error: " << error_msg;
        return false;
    }

    LOG(DEBUG) << "Accepted new connection, sd=" << intptr_t(new_socket->getSocketFd());

    // Set a write operation timeout for the new socket to 1ms to prevent system deadlocks and DoS.
    // The broker is the communication backbone, and as such it should never block on IO operations.
    // Read operations are polled (epoll) by the event loop, so we set the timeout on writes only.
    // We do this on internal (Unix Domain) sockets only, since we assume that external (Hardware)
    // sockets will never block indefinitely. Internal sockets are read by software processes,
    // which can potentially hang and result in the broker "hanging" on write operations.
    if (!new_socket->setWriteTimeout(1)) {
        LOG(WARNING) << "Failed setting 'write' timeout for fd: " << new_socket->getSocketFd();
    }

    // Add the newly accepted socket into the poll
    if (!register_socket_handlers(new_socket, false)) {
        LOG(ERROR) << "Failed adding new socket into the poll!";
        return false;
    }

    return true;
}

bool BrokerServer::register_socket_handlers(const std::shared_ptr<Socket> &sd, bool write_pending)
{
    EventLoop::EventHandlers handlers{
        // Handlers name
        .name = {},

        // Handle incoming data
        .on_read =
            [sd, this](int fd, EventLoop &loop) {
                bool fatal_error = false;
                if (!handle_msg(sd, &fatal_error) && fatal_error) {
                    LOG(ERROR) << "Shutting down FD (" << fd << ") after message handling failure";
                    disconnect(sd);
                    return true;
                }

                // The event loop doesn't call on_write for a readable socket, so write here too
                if (!flush_pending_message(sd)) {
                    disconnect(sd);
                }
                return true;
            },

        // Set below if a message is pending
        .on_write = nullptr,

        // Remove the socket on disconnections or errors
        .on_disconnect =
            [sd, this](int fd, EventLoop &loop) {
                // NOTE: Do NOT stop the broker on errors...
                socket_disconnected(sd);
                return true;
            },
        .on_error =
            [sd, this](int fd, EventLoop &loop) {
                // NOTE: Do NOT stop the broker on errors...
                socket_disconnected(sd);
                return true;
            },
    };

    if (write_pending) {
        handlers.on_write = [sd, this](int fd, EventLoop &loop) {
            if (!flush_pending_message(sd)) {
                disconnect(sd);
            }
            return true;
        };
    }

    return m_event_loop->register_handlers(sd->getSocketFd(), handlers);
}

bool BrokerServer::send_message(const std::shared_ptr<Socket> &sd, const messages::Message &msg)
{
    auto header = msg.header();
    auto frame  = msg.frame();
    iovec iov[] = {{.iov_base = &header, .iov_len = sizeof(header)},
                   {.iov_base = frame.data(), .iov_len = frame.len()}};

    auto written = write_available(sd->getSocketFd(), iov, sizeof(iov) / sizeof(iov[0]));
    if (written < 0) {
        return false;
    }

    const size_t size = sizeof(header) + frame.len();
    if (size_t(written) == size) {
        return true;
    }

    // Keep the rest until the client reads again
    LOG(WARNING) << "FD (" << sd->getSocketFd() << ") took " << written << " of " << size
                 << " bytes, keeping the rest pending";
    auto header_bytes = reinterpret_cast<const uint8_t *>(&header);
    std::vector<uint8_t> data(header_bytes, header_bytes + sizeof(header));
    data.insert(data.end(), frame.data(), frame.data() + frame.len());
    data.erase(data.begin(), data.begin() + written);

    auto &pending    = m_pending_messages[sd];
    pending.data     = std::move(data);
    pending.deadline = std::chrono::steady_clock::now() + m_pending_message_timeout;

    // Wait for the socket to become writable
    m_event_loop->remove_handlers(sd->getSocketFd());
    return register_socket_handlers(sd, true);
}

bool BrokerServer::flush_pending_message(const std::shared_ptr<Socket> &sd)
{
    auto pending_it = m_pending_messages.find(sd);
    if (pending_it == m_pending_messages.end()) {
        return true;
    }

    auto &pending = pending_it->second;
    auto fd       = sd->getSocketFd();
    if (std::chrono::steady_clock::now() >= pending.deadline) {
        LOG(ERROR) << "FD (" << fd << ") didn't read its pending message in time";
        return false;
    }

    iovec iov    = {.iov_base = pending.data.data(), .iov_len = pending.data.size()};
    auto written = write_available(fd, &iov, 1);
    if (written < 0) {
        return false;
    }

    pending.data.erase(pending.data.begin(), pending.data.begin() + written);
    if (!pending.data.empty()) {
        return true;
    }

    messages::MessagesDroppedNotificationMessage notification;
    auto metadata           = notification.metadata();
    metadata->overflow      = pending.dropped_overflow;
    metadata->unlisted_type = pending.dropped_unlisted_type;
    metadata->dropped_count = pending.dropped.size();
    std::copy(pending.dropped.begin(), pending.dropped.end(), metadata->dropped);
    m_pending_messages.erase(pending_it);

    // Stop waiting for the socket to become writable
    m_event_loop->remove_handlers(fd);
    if (!register_socket_handlers(sd, false)) {
        return false;
    }

    if (metadata->dropped_count == 0 && !metadata->overflow) {
        return true;
    }

    LOG(WARNING) << "Notifying FD (" << fd << ") of " << int(metadata->dropped_count)
                 << " dropped messages"
                 << (metadata->overflow || metadata->unlisted_type ? " and more" : "");
    return send_message(sd, notification);
}

void BrokerServer::disconnect(const std::shared_ptr<Socket> &sd)
{
    auto fd = sd->getSocketFd();
    socket_disconnected(sd);
    if (shutdown(fd, SHUT_RDWR) != 0 && errno != ENOTCONN) {
        LOG(ERROR) << "Failed shutting down FD (" << fd << "): " << strerror(errno);
    }
}

bool BrokerServer::socket_disconnected(std::shared_ptr<Socket> sd)
{
    LOG(DEBUG) << "Socket disconnected: FD(" << sd->getSocketFd() << ")";

    // Delete the Socket from the list of types subscriptions
    auto socket_types = m_soc_to_type.find(sd);
    if (socket_types != m_soc_to_type.end()) {
        for (auto &type : socket_types->second) {
            m_type_to_soc[type].erase(sd);
        }
        m_soc_to_type.erase(socket_types);
    }

    m_read_states.erase(sd);
    m_pending_messages.erase(sd);
    m_dropped_notification_subscribers.erase(sd);

    return true;
}

} // namespace broker
} // namespace transport
} // namespace beerocks
