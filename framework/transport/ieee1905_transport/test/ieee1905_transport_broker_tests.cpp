/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <gtest/gtest.h>

#include "../ieee1905_transport_broker.h"

#include <poll.h>
#include <sys/socket.h>
#include <sys/uio.h>

#include <thread>

#include <bcl/beerocks_event_loop_impl.h>
#include <bcl/beerocks_os_utils.h>
#include <bcl/beerocks_thread_base.h>

#include <beerocks/tlvf/beerocks_message.h>

#include <tlvf/CmduMessageTx.h>

#include <mapf/transport/ieee1905_transport_messages.h>

#include <easylogging++.h>

namespace beerocks {
namespace transport {
namespace broker {
namespace tests {

using namespace beerocks::transport::messages;

//////////////////////////////////////////////////////////////////////////////
////////////////////////////// Global Variables //////////////////////////////
//////////////////////////////////////////////////////////////////////////////

// UDS file for the tests
static const std::string broker_uds_file = "beerocks_broker_test_uds";

// Broker SocketServer listen buffer depth
static constexpr int broker_listen_buffer = 1;

// Default broker server timeout
static constexpr auto broker_timeout = std::chrono::milliseconds(100);

// Invalid message magic value
static constexpr uint32_t INVALID_MAGIC = 0x12345678;

//////////////////////////////////////////////////////////////////////////////
/////////////////////////////// Helper Classes ///////////////////////////////
//////////////////////////////////////////////////////////////////////////////

// Wrapper class for the BrokerServer for capturing errors
class BrokerServerWrapper : public BrokerServer {
public:
    // Inherit BrokerServer's constructor
    using BrokerServer::BrokerServer;

    bool error() { return m_error_occurred; }

    // Broker side of the connection that sent the last message
    std::shared_ptr<Socket> last_socket() { return m_last_socket; }

    void set_pending_message_timeout(std::chrono::milliseconds timeout)
    {
        m_pending_message_timeout = timeout;
    }

protected:
    bool m_error_occurred = false;
    std::shared_ptr<Socket> m_last_socket;

    bool handle_msg(std::shared_ptr<Socket> sd, bool *fatal_error = nullptr) override
    {
        m_last_socket = sd;
        if (BrokerServer::handle_msg(sd, fatal_error) == false) {
            m_error_occurred = true;
            return false;
        }

        m_error_occurred = false;
        return true;
    }
};

//////////////////////////////////////////////////////////////////////////////
/////////////////////////////////// Tests ////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////

// Suppress cppcheck syntax error for gtest TEST macro
// cppcheck-suppress syntaxError
TEST(broker_server, setup)
{
    // Configure easylogging++ formatting
    el::Configurations defaultConf;
    defaultConf.setToDefault();
    defaultConf.setGlobally(el::ConfigurationType::Format,
                            "%level %datetime{%H:%m:%s:%g} <%thread> %fbase[%line] --> %msg");

    // el::Loggers::addFlag(el::LoggingFlag::ColoredTerminalOutput);
    el::Loggers::reconfigureLogger("default", defaultConf);
}

TEST(transport_message, maximum_cmdu_fits_in_transport_frame)
{
    CmduTxMessage message;
    message.metadata()->length = Message::kMaxCmduLength;
    message.data();

    EXPECT_EQ(sizeof(CmduXxMessage::Metadata) + Message::kMaxCmduLength, message.len());
    EXPECT_LE(message.len(), Message::kMaxFrameLength);
}

TEST(broker_server, maximum_cmdu_transport_message)
{
    auto server_socket = std::make_shared<SocketServer>(broker_uds_file, broker_listen_buffer);
    auto event_loop    = std::make_shared<EventLoopImpl>(broker_timeout);
    BrokerServerWrapper broker_wrapper(server_socket, event_loop);

    size_t received_length = 0;
    broker_wrapper.register_external_message_handler(
        [&](std::unique_ptr<messages::Message> &msg, BrokerServer &broker) -> bool {
            received_length = msg->len();
            return true;
        });
    ASSERT_TRUE(broker_wrapper.start());

    CmduTxMessage message;
    message.metadata()->length = Message::kMaxCmduLength;
    message.data();

    SocketClient sock(broker_uds_file);
    ASSERT_EQ(1, event_loop->run()); // Accept the connection
    ASSERT_TRUE(messages::send_transport_message(sock, message));
    ASSERT_EQ(1, event_loop->run()); // Process

    EXPECT_EQ(message.len(), received_length);
    EXPECT_FALSE(broker_wrapper.error());
    ASSERT_TRUE(broker_wrapper.stop());
}

TEST(broker_server, fragmented_header_and_payload)
{
    auto server_socket = std::make_shared<SocketServer>(broker_uds_file, broker_listen_buffer);
    auto event_loop    = std::make_shared<EventLoopImpl>(broker_timeout);
    BrokerServerWrapper broker_wrapper(server_socket, event_loop);

    size_t messages_received = 0;
    broker_wrapper.register_internal_message_handler(
        [&](std::unique_ptr<messages::Message> &msg, BrokerServer &broker) -> bool {
            ++messages_received;
            return true;
        });
    ASSERT_TRUE(broker_wrapper.start());

    Message::Frame frame(32);
    Message message(Type::InterfaceConfigurationRequestMessage, {frame});
    auto header       = message.header();
    auto header_bytes = reinterpret_cast<const uint8_t *>(&header);

    SocketClient sock(broker_uds_file);
    ASSERT_EQ(1, event_loop->run()); // Accept the connection

    constexpr size_t first_header_part = 5;
    ASSERT_EQ(first_header_part, sock.writeBytes(header_bytes, first_header_part));
    ASSERT_EQ(1, event_loop->run());
    EXPECT_EQ(0U, messages_received);
    EXPECT_FALSE(broker_wrapper.error());
    EXPECT_EQ(0, event_loop->run()); // Partial header was consumed; socket is no longer readable.

    ASSERT_EQ(
        sizeof(header) - first_header_part,
        sock.writeBytes(header_bytes + first_header_part, sizeof(header) - first_header_part));
    ASSERT_EQ(1, event_loop->run());
    EXPECT_EQ(0U, messages_received);
    EXPECT_FALSE(broker_wrapper.error());
    EXPECT_EQ(0, event_loop->run()); // Header was consumed while waiting for the payload.

    constexpr size_t first_payload_part = 11;
    ASSERT_EQ(first_payload_part, sock.writeBytes(frame.data(), first_payload_part));
    ASSERT_EQ(1, event_loop->run());
    EXPECT_EQ(0U, messages_received);
    EXPECT_FALSE(broker_wrapper.error());
    EXPECT_EQ(0, event_loop->run()); // Partial payload was buffered; socket is not left readable.

    ASSERT_EQ(frame.len() - first_payload_part,
              sock.writeBytes(frame.data() + first_payload_part, frame.len() - first_payload_part));
    ASSERT_EQ(1, event_loop->run());
    EXPECT_EQ(1U, messages_received);
    EXPECT_FALSE(broker_wrapper.error());

    ASSERT_TRUE(broker_wrapper.stop());
}

TEST(broker_server, invalid_message_magic)
{
    auto server_socket = std::make_shared<SocketServer>(broker_uds_file, broker_listen_buffer);
    auto event_loop    = std::make_shared<EventLoopImpl>(broker_timeout);
    BrokerServerWrapper broker_wrapper(server_socket, event_loop);

    ASSERT_TRUE(broker_wrapper.start());

    // Register a dummy internal message handler
    broker_wrapper.register_internal_message_handler(
        [](std::unique_ptr<messages::Message> &msg, BrokerServer &broker) -> bool { return true; });

    // Create a random message
    messages::Message dummy;

    // Invalid header
    messages::Message::Header header;
    header.magic = INVALID_MAGIC;

    SocketClient sock1(broker_uds_file);
    ASSERT_EQ(1, event_loop->run()); // Accept the connection

    LOG(DEBUG) << "Sending INVALID magic...";
    ASSERT_TRUE(messages::send_transport_message(sock1, dummy, &header));
    ASSERT_EQ(1, event_loop->run()); // Process
    ASSERT_TRUE(broker_wrapper.error());
    ASSERT_EQ(1, event_loop->run()); // Process the shutdown socket event.

    // A framing error closes the offending client. Reconnect before sending another message.
    SocketClient sock2(broker_uds_file);
    ASSERT_EQ(1, event_loop->run()); // Accept the connection

    LOG(DEBUG) << "Sending VALID magic...";
    ASSERT_TRUE(messages::send_transport_message(sock2, dummy));
    ASSERT_EQ(1, event_loop->run());
    ASSERT_FALSE(broker_wrapper.error());

    ASSERT_TRUE(broker_wrapper.stop());
}

TEST(broker_server, oversized_message_length)
{
    auto server_socket = std::make_shared<SocketServer>(broker_uds_file, broker_listen_buffer);
    auto event_loop    = std::make_shared<EventLoopImpl>(broker_timeout);
    BrokerServerWrapper broker_wrapper(server_socket, event_loop);

    ASSERT_TRUE(broker_wrapper.start());

    messages::Message::Header header;
    header.len = Message::kMaxFrameLength + 1;

    SocketClient sock(broker_uds_file);
    ASSERT_EQ(1, event_loop->run()); // Accept the connection

    ASSERT_EQ(sizeof(header),
              sock.writeBytes(reinterpret_cast<const uint8_t *>(&header), sizeof(header)));
    ASSERT_EQ(1, event_loop->run()); // Process and disconnect the client
    ASSERT_TRUE(broker_wrapper.error());

    ASSERT_TRUE(broker_wrapper.stop());
}

TEST(broker_server, subscribe_empty_message)
{
    auto server_socket = std::make_shared<SocketServer>(broker_uds_file, broker_listen_buffer);
    auto event_loop    = std::make_shared<EventLoopImpl>(broker_timeout);
    BrokerServerWrapper broker_wrapper(server_socket, event_loop);

    ASSERT_TRUE(broker_wrapper.start());

    // Create a subscribe message
    SubscribeMessage subscribe;
    subscribe.metadata()->type = SubscribeMessage::ReqType::SUBSCRIBE;

    // Connect to the broker and send the message
    SocketClient sock1(broker_uds_file);
    ASSERT_EQ(1, event_loop->run()); // Accept the connection

    ASSERT_TRUE(messages::send_transport_message(sock1, subscribe));
    ASSERT_EQ(1, event_loop->run()); // Process

    ASSERT_TRUE(broker_wrapper.error());

    // A valid frame with invalid message contents is a non-fatal handler error. The same client
    // connection must remain usable for subsequent messages.
    subscribe.metadata()->msg_types_count    = 1;
    subscribe.metadata()->msg_types[0].value = 5;
    ASSERT_TRUE(messages::send_transport_message(sock1, subscribe));
    ASSERT_EQ(1, event_loop->run()); // Process on the existing connection
    ASSERT_FALSE(broker_wrapper.error());

    ASSERT_TRUE(broker_wrapper.stop());
}

TEST(broker_server, subscribe_single_type)
{
    auto server_socket = std::make_shared<SocketServer>(broker_uds_file, broker_listen_buffer);
    auto event_loop    = std::make_shared<EventLoopImpl>(broker_timeout);
    BrokerServerWrapper broker_wrapper(server_socket, event_loop);

    ASSERT_TRUE(broker_wrapper.start());

    // Create a subscribe message
    SubscribeMessage subscribe;
    subscribe.metadata()->type               = SubscribeMessage::ReqType::SUBSCRIBE;
    subscribe.metadata()->msg_types_count    = 1;
    subscribe.metadata()->msg_types[0].value = 5;

    // Connect to the broker and send the message
    SocketClient sock1(broker_uds_file);
    ASSERT_EQ(1, event_loop->run()); // Accept the connection

    ASSERT_TRUE(messages::send_transport_message(sock1, subscribe));
    ASSERT_EQ(1, event_loop->run()); // Process

    ASSERT_FALSE(broker_wrapper.error());

    ASSERT_TRUE(broker_wrapper.stop());
}

TEST(broker_server, subscribe_multiple_types)
{
    auto server_socket = std::make_shared<SocketServer>(broker_uds_file, broker_listen_buffer);
    auto event_loop    = std::make_shared<EventLoopImpl>(broker_timeout);
    BrokerServerWrapper broker_wrapper(server_socket, event_loop);

    ASSERT_TRUE(broker_wrapper.start());

    // Create a subscribe message
    SubscribeMessage subscribe;
    subscribe.metadata()->type               = SubscribeMessage::ReqType::SUBSCRIBE;
    subscribe.metadata()->msg_types_count    = 3;
    subscribe.metadata()->msg_types[0].value = 1;
    subscribe.metadata()->msg_types[1].value = 2;
    subscribe.metadata()->msg_types[2].value = 3;

    // Connect to the broker and send the message
    SocketClient sock1(broker_uds_file);
    ASSERT_EQ(1, event_loop->run()); // Accept the connection

    ASSERT_TRUE(messages::send_transport_message(sock1, subscribe));
    ASSERT_EQ(1, event_loop->run()); // Process

    ASSERT_FALSE(broker_wrapper.error());

    ASSERT_TRUE(broker_wrapper.stop());
}

TEST(broker_server, unsubscribe_empty_message)
{
    auto server_socket = std::make_shared<SocketServer>(broker_uds_file, broker_listen_buffer);
    auto event_loop    = std::make_shared<EventLoopImpl>(broker_timeout);
    BrokerServerWrapper broker_wrapper(server_socket, event_loop);

    ASSERT_TRUE(broker_wrapper.start());

    // Create a subscribe message
    SubscribeMessage subscribe;
    subscribe.metadata()->type = SubscribeMessage::ReqType::UNSUBSCRIBE;

    // Connect to the broker and send the message
    SocketClient sock1(broker_uds_file);
    ASSERT_EQ(1, event_loop->run()); // Accept the connection

    ASSERT_TRUE(messages::send_transport_message(sock1, subscribe));
    ASSERT_EQ(1, event_loop->run()); // Process

    ASSERT_TRUE(broker_wrapper.error());

    ASSERT_TRUE(broker_wrapper.stop());
}

TEST(broker_server, unsubscribe_single_type)
{
    auto server_socket = std::make_shared<SocketServer>(broker_uds_file, broker_listen_buffer);
    auto event_loop    = std::make_shared<EventLoopImpl>(broker_timeout);
    BrokerServerWrapper broker_wrapper(server_socket, event_loop);

    ASSERT_TRUE(broker_wrapper.start());

    // Create a subscribe message
    SubscribeMessage subscribe;
    subscribe.metadata()->type               = SubscribeMessage::ReqType::UNSUBSCRIBE;
    subscribe.metadata()->msg_types_count    = 1;
    subscribe.metadata()->msg_types[0].value = 5;

    // Connect to the broker and send the message
    SocketClient sock1(broker_uds_file);
    ASSERT_EQ(1, event_loop->run()); // Accept the connection

    ASSERT_TRUE(messages::send_transport_message(sock1, subscribe));
    ASSERT_EQ(1, event_loop->run()); // Process

    ASSERT_FALSE(broker_wrapper.error());

    ASSERT_TRUE(broker_wrapper.stop());
}

TEST(broker_server, unsubscribe_multiple_types)
{
    auto server_socket = std::make_shared<SocketServer>(broker_uds_file, broker_listen_buffer);
    auto event_loop    = std::make_shared<EventLoopImpl>(broker_timeout);
    BrokerServerWrapper broker_wrapper(server_socket, event_loop);

    ASSERT_TRUE(broker_wrapper.start());

    // Create a subscribe message
    SubscribeMessage subscribe;
    subscribe.metadata()->type               = SubscribeMessage::ReqType::UNSUBSCRIBE;
    subscribe.metadata()->msg_types_count    = 3;
    subscribe.metadata()->msg_types[0].value = 1;
    subscribe.metadata()->msg_types[1].value = 2;
    subscribe.metadata()->msg_types[2].value = 3;

    // Connect to the broker and send the message
    SocketClient sock1(broker_uds_file);
    ASSERT_EQ(1, event_loop->run()); // Accept the connection

    ASSERT_TRUE(messages::send_transport_message(sock1, subscribe));
    ASSERT_EQ(1, event_loop->run()); // Process

    ASSERT_FALSE(broker_wrapper.error());

    ASSERT_TRUE(broker_wrapper.stop());
}

TEST(broker_server, subscribe_unsubscribe)
{
    auto server_socket = std::make_shared<SocketServer>(broker_uds_file, broker_listen_buffer);
    auto event_loop    = std::make_shared<EventLoopImpl>(broker_timeout);
    BrokerServerWrapper broker_wrapper(server_socket, event_loop);

    ASSERT_TRUE(broker_wrapper.start());

    // Create a subscribe message
    SubscribeMessage subscribe;
    subscribe.metadata()->type               = SubscribeMessage::ReqType::SUBSCRIBE;
    subscribe.metadata()->msg_types_count    = 3;
    subscribe.metadata()->msg_types[0].value = 1;
    subscribe.metadata()->msg_types[1].value = 2;
    subscribe.metadata()->msg_types[2].value = 3;

    // Connect to the broker and send the message
    SocketClient sock1(broker_uds_file);
    ASSERT_EQ(1, event_loop->run()); // Accept the connection
    ASSERT_FALSE(broker_wrapper.error());

    ASSERT_TRUE(messages::send_transport_message(sock1, subscribe));
    ASSERT_EQ(1, event_loop->run()); // Process
    ASSERT_FALSE(broker_wrapper.error());

    // Unsubscribe
    subscribe.metadata()->type = SubscribeMessage::ReqType::UNSUBSCRIBE;
    ASSERT_TRUE(messages::send_transport_message(sock1, subscribe));
    ASSERT_EQ(1, event_loop->run()); // Process
    ASSERT_FALSE(broker_wrapper.error());

    ASSERT_TRUE(broker_wrapper.stop());
}

TEST(broker_server, subscribe_too_many_types)
{
    auto server_socket = std::make_shared<SocketServer>(broker_uds_file, broker_listen_buffer);
    auto event_loop    = std::make_shared<EventLoopImpl>(broker_timeout);
    BrokerServerWrapper broker_wrapper(server_socket, event_loop);

    ASSERT_TRUE(broker_wrapper.start());

    // The count is above the size of the types array
    SubscribeMessage subscribe;
    subscribe.metadata()->type            = SubscribeMessage::ReqType::SUBSCRIBE;
    subscribe.metadata()->msg_types_count = SubscribeMessage::MAX_SUBSCRIBE_TYPES + 1;

    SocketClient sock1(broker_uds_file);
    ASSERT_EQ(1, event_loop->run()); // Accept the connection

    ASSERT_TRUE(messages::send_transport_message(sock1, subscribe));
    ASSERT_EQ(1, event_loop->run()); // Process

    EXPECT_TRUE(broker_wrapper.error());

    ASSERT_TRUE(broker_wrapper.stop());
}

// CMDU type the client of PendingMessageTest subscribes to
static constexpr uint16_t test_msg_type  = 0x0001;
static constexpr uint16_t other_msg_type = 0x0002;

static sMacAddr test_mac(uint8_t id)
{
    sMacAddr mac = {};
    mac.oct[0]   = 0x02;
    mac.oct[5]   = id;
    return mac;
}

// CMDU from src with a payload in which corruption shows
static CmduRxMessage make_cmdu(const sMacAddr &src, size_t length = 64,
                               uint16_t msg_type = test_msg_type)
{
    CmduRxMessage message;
    message.metadata()->msg_type = msg_type;
    message.metadata()->length   = length;
    std::copy_n(src.oct, sizeof(src.oct), message.metadata()->src);

    auto data = message.data();
    for (size_t i = 0; i < length; ++i) {
        data[i] = uint8_t(i);
    }
    return message;
}

// Broker with one client that doesn't read its messages at once
class PendingMessageTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        ASSERT_TRUE(m_broker.start());
        ASSERT_EQ(1, m_event_loop->run()); // Accept the connection
    }

    void TearDown() override { m_broker.stop(); }

    // Subscribe the client to test_msg_type and, if opt_in, to dropped-message notifications and
    // other_msg_type
    void subscribe(bool opt_in)
    {
        SubscribeMessage subscribe;
        subscribe.metadata()->type              = SubscribeMessage::ReqType::SUBSCRIBE;
        subscribe.metadata()->msg_types_count   = opt_in ? 3 : 1;
        subscribe.metadata()->msg_types[0].bits = {
            .internal = 0, .vendor_specific = 0, .reserved = 0, .type = test_msg_type};
        subscribe.metadata()->msg_types[1].bits = {
            .internal        = 1,
            .vendor_specific = 0,
            .reserved        = 0,
            .type            = uint32_t(Type::MessagesDroppedNotificationMessage)};
        subscribe.metadata()->msg_types[2].bits = {
            .internal = 0, .vendor_specific = 0, .reserved = 0, .type = other_msg_type};
        m_test_type = subscribe.metadata()->msg_types[0];

        ASSERT_TRUE(messages::send_transport_message(m_client, subscribe));
        ASSERT_EQ(1, m_event_loop->run()); // Process
        ASSERT_FALSE(m_broker.error());

        // Use the smallest buffer on the broker side
        m_broker_side = m_broker.last_socket();
        ASSERT_NE(nullptr, m_broker_side);
        int size = 1;
        ASSERT_EQ(0, setsockopt(m_broker_side->getSocketFd(), SOL_SOCKET, SO_SNDBUF, &size,
                                sizeof(size)));
    }

    // Fill the broker side buffer with whole messages, so that the next write writes nothing
    size_t fill()
    {
        auto filler = make_cmdu(test_mac(0xff));
        auto header = filler.header();
        auto frame  = filler.frame();
        iovec iov[] = {{.iov_base = &header, .iov_len = sizeof(header)},
                       {.iov_base = frame.data(), .iov_len = frame.len()}};
        msghdr msg{};
        msg.msg_iov    = iov;
        msg.msg_iovlen = 2;

        // The smallest buffer takes a few messages, so stop at a bound
        for (size_t count = 0; count < 1000; ++count) {
            auto written = sendmsg(m_broker_side->getSocketFd(), &msg, MSG_DONTWAIT | MSG_NOSIGNAL);
            if (written < 0) {
                EXPECT_EQ(EAGAIN, errno);
                return count;
            }

            // A small write is written whole or not at all
            if (size_t(written) != sizeof(header) + frame.len()) {
                ADD_FAILURE() << "Partial filler write of " << written << " bytes";
                return 0;
            }
        }
        ADD_FAILURE() << "The socket buffer didn't fill";
        return 0;
    }

    // Run the broker until the client receives the next message
    std::unique_ptr<Message> receive()
    {
        for (int attempt = 0; attempt < 50; ++attempt) {
            Message::ReadStatus status;
            auto message = read_transport_message(m_client, m_read_state, status);
            if (message || status == Message::ReadStatus::Error) {
                return message;
            }
            m_event_loop->run();
        }
        return nullptr;
    }

    // Read the messages written by fill()
    void receive_fillers(size_t count)
    {
        for (size_t i = 0; i < count; ++i) {
            ASSERT_NE(nullptr, receive());
        }
    }

    // True if the broker closed the connection, even if the client has data left to read
    bool closed()
    {
        pollfd fd{m_client.getSocketFd(), POLLRDHUP, 0};
        return poll(&fd, 1, 0) == 1 && (fd.revents & POLLRDHUP);
    }

    std::shared_ptr<EventLoopImpl> m_event_loop = std::make_shared<EventLoopImpl>(broker_timeout);
    BrokerServerWrapper m_broker{
        std::make_shared<SocketServer>(broker_uds_file, broker_listen_buffer), m_event_loop};
    SocketClient m_client{broker_uds_file};
    std::shared_ptr<Socket> m_broker_side;
    SubscribeMessage::MsgType m_test_type;
    Message::ReadState m_read_state;
};

TEST_F(PendingMessageTest, zero_byte_write_keeps_message_pending)
{
    ASSERT_NO_FATAL_FAILURE(subscribe(false));
    auto fillers = fill();
    ASSERT_GT(fillers, 0U);

    // Nothing of the message fits, yet the client stays connected and gets it after the fillers
    auto message = make_cmdu(test_mac(1));
    ASSERT_TRUE(m_broker.publish(message));
    ASSERT_NO_FATAL_FAILURE(receive_fillers(fillers));

    auto received = receive();
    ASSERT_NE(nullptr, received);
    EXPECT_EQ(message.frame().str(), received->frame().str());
    EXPECT_FALSE(closed());
}

TEST_F(PendingMessageTest, partial_write_keeps_rest_pending)
{
    ASSERT_NO_FATAL_FAILURE(subscribe(false));

    // Only part of the message fits, the rest follows when the client reads
    auto message =
        make_cmdu(test_mac(1), std::min<size_t>(16 * 1024, size_t(Message::kMaxCmduLength)));
    ASSERT_TRUE(m_broker.publish(message));
    auto bytes_ready = m_client.getBytesReady();
    EXPECT_GT(bytes_ready, 0);
    EXPECT_LT(size_t(bytes_ready), sizeof(Message::Header) + message.len());

    auto received = receive();
    ASSERT_NE(nullptr, received);
    EXPECT_EQ(message.frame().str(), received->frame().str());
    EXPECT_FALSE(closed());
}

TEST_F(PendingMessageTest, next_message_disconnects_client_without_opt_in)
{
    ASSERT_NO_FATAL_FAILURE(subscribe(false));
    ASSERT_GT(fill(), 0U);

    ASSERT_TRUE(m_broker.publish(make_cmdu(test_mac(1))));
    EXPECT_FALSE(closed());
    ASSERT_TRUE(m_broker.publish(make_cmdu(test_mac(2))));
    EXPECT_TRUE(closed());
}

TEST_F(PendingMessageTest, opted_in_client_learns_dropped_messages)
{
    ASSERT_NO_FATAL_FAILURE(subscribe(true));
    auto fillers = fill();

    auto pending = make_cmdu(test_mac(1));
    ASSERT_TRUE(m_broker.publish(pending));
    ASSERT_TRUE(m_broker.publish(make_cmdu(test_mac(2))));
    ASSERT_TRUE(m_broker.publish(make_cmdu(test_mac(3))));
    ASSERT_TRUE(m_broker.publish(make_cmdu(test_mac(2))));

    // The pending message arrives intact, then the notification lists each dropped one once
    ASSERT_NO_FATAL_FAILURE(receive_fillers(fillers));
    auto received = receive();
    ASSERT_NE(nullptr, received);
    EXPECT_EQ(pending.frame().str(), received->frame().str());

    auto notification = receive();
    ASSERT_NE(nullptr, notification);
    ASSERT_EQ(Type::MessagesDroppedNotificationMessage, notification->type());
    auto metadata = dynamic_cast<MessagesDroppedNotificationMessage &>(*notification).metadata();
    EXPECT_EQ(0, metadata->overflow);
    ASSERT_EQ(2, metadata->dropped_count);
    EXPECT_EQ(m_test_type.value, metadata->dropped[0].type.value);
    EXPECT_EQ(test_mac(2), metadata->dropped[0].src);
    EXPECT_EQ(m_test_type.value, metadata->dropped[1].type.value);
    EXPECT_EQ(test_mac(3), metadata->dropped[1].src);
    EXPECT_FALSE(closed());
}

TEST_F(PendingMessageTest, dropped_notification_reports_overflow)
{
    ASSERT_NO_FATAL_FAILURE(subscribe(true));
    auto fillers = fill();

    ASSERT_TRUE(m_broker.publish(make_cmdu(test_mac(0))));
    for (uint8_t id = 1; id <= MessagesDroppedNotificationMessage::MAX_DROPPED_MESSAGES + 1; ++id) {
        ASSERT_TRUE(m_broker.publish(make_cmdu(test_mac(id))));
    }

    ASSERT_NO_FATAL_FAILURE(receive_fillers(fillers));
    ASSERT_NE(nullptr, receive());

    auto notification = receive();
    ASSERT_NE(nullptr, notification);
    ASSERT_EQ(Type::MessagesDroppedNotificationMessage, notification->type());
    auto metadata = dynamic_cast<MessagesDroppedNotificationMessage &>(*notification).metadata();
    EXPECT_EQ(1, metadata->overflow);
    EXPECT_EQ(0, metadata->unlisted_type);
    EXPECT_EQ(int(MessagesDroppedNotificationMessage::MAX_DROPPED_MESSAGES),
              int(metadata->dropped_count));
}

TEST_F(PendingMessageTest, dropped_notification_reports_unlisted_type)
{
    ASSERT_NO_FATAL_FAILURE(subscribe(true));
    auto fillers = fill();

    // Once the list is full, a message of a type not listed is reported apart from the overflow
    ASSERT_TRUE(m_broker.publish(make_cmdu(test_mac(0))));
    for (uint8_t id = 1; id <= MessagesDroppedNotificationMessage::MAX_DROPPED_MESSAGES; ++id) {
        ASSERT_TRUE(m_broker.publish(make_cmdu(test_mac(id))));
    }
    ASSERT_TRUE(m_broker.publish(make_cmdu(test_mac(1), 64, other_msg_type)));

    ASSERT_NO_FATAL_FAILURE(receive_fillers(fillers));
    ASSERT_NE(nullptr, receive());

    auto notification = receive();
    ASSERT_NE(nullptr, notification);
    ASSERT_EQ(Type::MessagesDroppedNotificationMessage, notification->type());
    auto metadata = dynamic_cast<MessagesDroppedNotificationMessage &>(*notification).metadata();
    EXPECT_EQ(0, metadata->overflow);
    EXPECT_EQ(1, metadata->unlisted_type);
}

TEST_F(PendingMessageTest, pending_message_timeout_disconnects_client)
{
    m_broker.set_pending_message_timeout(std::chrono::milliseconds(1));
    ASSERT_NO_FATAL_FAILURE(subscribe(true));
    ASSERT_GT(fill(), 0U);

    // Not the timeout itself, but the next write attempt after it disconnects even a client that
    // opted in
    ASSERT_TRUE(m_broker.publish(make_cmdu(test_mac(1))));
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    EXPECT_FALSE(closed());
    ASSERT_TRUE(m_broker.publish(make_cmdu(test_mac(2))));
    EXPECT_TRUE(closed());
}

} // namespace tests
} // namespace broker
} // namespace transport
} // namespace beerocks
