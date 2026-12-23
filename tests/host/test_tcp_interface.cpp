// TCPClientInterface (src/core/transport) on a socketpair (fakes/NetworkClient.h): what belongs to one connection,
// packets the IFAC mask refuses, and the socket's life against the uplink's.
#include "check.h"
#include "transport/TCPClientInterface.h"
#include "transport/Ifac.h"
#include "Arduino.h"
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>

using Bytes = std::vector<uint8_t>;
using handheld::TxOffer;

static uint32_t uplink = 1;  // 0 = none

// As the firmware's hook with IFAC on: a clear packet above 500 bytes is refused (rns-lite ifac.rs).
static bool mask(uint8_t, const uint8_t* in, size_t n, uint8_t* out, size_t cap, size_t* outLen) {
    if (n > 500 || n + 16 > cap) return false;
    std::memcpy(out, in, n);
    std::memset(out + n, 0, 16);
    *outLen = n + 16;
    return true;
}

struct Rig {
    TCPClientInterface tcp{"hub", 4242, "test"};
    std::vector<Bytes> got;
    Rig() {
        uplink = 1;
        handheld::ifac::hooks = {};
        TCPClientInterface::setUplink([] { return uplink; });
        tcp.setRawSink([this](const uint8_t* p, size_t n) { got.emplace_back(p, p + n); });
        CHECK(tcp.start());
        fake::runTask();
        tcp.loop();
        CHECK(tcp.isConnected());
    }
    void hubSends(const Bytes& b) {
        CHECK_EQ(::send(fake::hubFd, b.data(), b.size(), 0), ssize_t(b.size()));
        tcp.loop();
    }
    int tcp_fd() const { return fake::clientFd; }
    size_t onWire() {
        uint8_t b[2048];
        const auto n = ::recv(fake::hubFd, b, sizeof b, MSG_DONTWAIT);
        return n > 0 ? size_t(n) : 0;
    }
};
// Header2 packet, so that the interface learns the hub's transport id (0x22...).
static Bytes fromHub() {
    Bytes b(42, 0x22);
    b[0] = 0x7E;
    b[1] = 0x50;
    b[2] = 0;
    b[41] = 0x7E;
    return b;
}
static Bytes data(size_t n) { Bytes b(n, 0x33); b[0] = 0x00; b[1] = 0; return b; }  // Header1, single, DATA

TEST(header1_is_wrapped_once_the_hub_is_known) {
    Rig r;
    const Bytes p = data(100);
    CHECK(r.tcp.sendRaw(p.data(), p.size()));
    CHECK_EQ(r.onWire(), size_t(102));
    r.hubSends(fromHub());
    CHECK_EQ(r.got.size(), size_t(1));
    CHECK(r.tcp.sendRaw(p.data(), p.size()));
    CHECK_EQ(r.onWire(), size_t(118));
}

TEST(a_packet_the_mask_refuses_is_rejected_not_blocked) {
    Rig r;
    r.hubSends(fromHub());
    handheld::ifac::hooks.mask = mask;
    const Bytes fits = data(484), over = data(485);
    CHECK(r.tcp.offerRaw(fits.data(), fits.size()) == TxOffer::Started);
    CHECK_EQ(r.onWire(), size_t(484 + 16 + 16 + 2));
    CHECK(r.tcp.offerRaw(over.data(), over.size()) == TxOffer::Rejected);
    CHECK(r.tcp.isConnected());
    Bytes link = data(500);  // link packets are not wrapped: the full MTU goes out
    link[0] = 0x0C;
    CHECK(r.tcp.offerRaw(link.data(), link.size()) == TxOffer::Started);
}

TEST(a_new_connection_does_not_use_the_old_hub_id) {
    Rig r;
    r.hubSends(fromHub());
    r.hubSends({0x7E, 1, 2});  // and a frame cut by the disconnection
    CHECK(r.tcp.retarget("hub", 4242));
    CHECK(r.tcp.start());
    fake::runTask();
    CHECK(r.tcp.isConnected());  // the pump may send before the next loop()
    const Bytes p = data(100);
    CHECK(r.tcp.sendRaw(p.data(), p.size()));
    CHECK_EQ(r.onWire(), size_t(102));
}

TEST(a_reconnection_by_loop_starts_clean_too) {
    Rig r;
    r.hubSends(fromHub());
    uplink = 0;
    r.tcp.loop();
    CHECK(!r.tcp.isConnected());
    const Bytes p = data(100);
    CHECK(r.tcp.offerRaw(p.data(), p.size()) == TxOffer::Blocked);
    uplink = 1;
    fake::now += 1100;
    r.tcp.loop();
    fake::runTask();
    CHECK(r.tcp.isConnected());
    CHECK(r.tcp.sendRaw(p.data(), p.size()));
    CHECK_EQ(r.onWire(), size_t(102));
}

TEST(no_connection_attempt_and_no_socket_without_uplink) {
    Rig r;
    const uint32_t generation = r.tcp.generation();
    uplink = 0;
    for (int i = 0; i < 100; ++i) { fake::now += 1000; r.tcp.loop(); }
    CHECK_EQ(r.tcp.generation(), generation);
    // The uplink goes away while the connect task runs.
    uplink = 1;
    r.tcp.loop();
    uplink = 0;
    fake::runTask();
    r.tcp.loop();
    CHECK(!r.tcp.isConnected());
}

TEST(nothing_goes_out_once_the_uplink_is_gone) {
    Rig r;
    uplink = 0;  // the pump runs before loop() closes the socket
    const Bytes p = data(100);
    CHECK(!r.tcp.isConnected());
    CHECK(r.tcp.offerRaw(p.data(), p.size()) == TxOffer::Blocked);
    CHECK_EQ(r.onWire(), size_t(0));
}

static bool open(int fd) { return ::fcntl(fd, F_GETFD) != -1; }

TEST(the_socket_is_closed_after_the_hub_closed_its_side) {
    Rig r;
    const int ours = r.tcp_fd();
    fake::hubCloses();
    CHECK(open(ours));
    r.tcp.loop();
    CHECK(!open(ours));
    Rig s;  // also when the uplink goes, or on stop()
    int fd = s.tcp_fd();
    fake::hubCloses();
    uplink = 0;
    s.tcp.loop();
    CHECK(!open(fd));
    Rig t;
    fd = t.tcp_fd();
    fake::hubCloses();
    t.tcp.stop();
    CHECK(!open(fd));
}

// Wi-Fi <-> LTE: never without an uplink, but the socket belongs to the old one.
TEST(a_socket_is_not_used_on_another_uplink) {
    Rig r;
    const Bytes p = data(100);
    const int old = r.tcp_fd();
    uplink = 2;
    CHECK(!r.tcp.isConnected());
    CHECK(r.tcp.offerRaw(p.data(), p.size()) == TxOffer::Blocked);
    CHECK_EQ(r.onWire(), size_t(0));
    r.tcp.loop();
    CHECK(!open(old));
    fake::now += 1100;
    r.tcp.loop();
    uplink = 3;  // and again while the connection is being made
    fake::runTask();
    CHECK(!r.tcp.isConnected());
    r.tcp.loop();
    fake::now += 1100;
    r.tcp.loop();
    fake::runTask();
    CHECK(r.tcp.isConnected());
    CHECK(r.tcp.sendRaw(p.data(), p.size()));
}

TEST(an_uplink_change_during_framing_stops_the_send) {
    Rig r;
    handheld::ifac::hooks.mask = [](uint8_t i, const uint8_t* in, size_t n, uint8_t* out, size_t cap, size_t* len) {
        uplink = 2;
        return mask(i, in, n, out, cap, len);
    };
    const Bytes p = data(100);
    CHECK(r.tcp.offerRaw(p.data(), p.size()) == TxOffer::Blocked);
    CHECK_EQ(r.onWire(), size_t(0));
}

// D43: a half-open connection ends after idle + count * interval without anything received (lwIP tcp_slowtmr).
TEST(keepalive_follows_the_uplink) {
    const auto opt = [](int level, int name) { return fake::options[{level, name}]; };
    const auto deadAfter = [&] {
        return opt(IPPROTO_TCP, TCP_KEEPIDLE) + opt(IPPROTO_TCP, TCP_KEEPCNT) * opt(IPPROTO_TCP, TCP_KEEPINTVL);
    };
    Rig r;
    CHECK_EQ(opt(SOL_SOCKET, SO_KEEPALIVE), 1);
    CHECK_EQ(deadAfter(), 60);
    TCPClientInterface::setMetered(true);
    uplink = 2;
    r.tcp.loop();
    fake::now += 1100;
    r.tcp.loop();
    fake::runTask();
    CHECK(r.tcp.isConnected());
    CHECK_EQ(opt(SOL_SOCKET, SO_KEEPALIVE), 1);
    CHECK_EQ(deadAfter(), 120);
    TCPClientInterface::setMetered(false);
}

int main() { return bothy_test::runAll(); }
