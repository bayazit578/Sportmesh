#include <arpa/inet.h>
#include <poll.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <iomanip>
#include <iostream>
#include <string>
#include <cstdlib>

// MeOS single punch: type(u8), control(u16), card(i32), day(i32),
// time(i32, tenths since midnight). All multibyte fields are little endian.
// Protocol reference: https://www.melin.nu/meos/sendpunch.zip
static constexpr uint16_t kTestControl = 31;
static constexpr uint32_t kTestTimeTenths = 363300; // 10:05:30

struct CardMapping {
    std::array<uint8_t, 10> uid;
    uint32_t meosCard;
};

static constexpr std::array<CardMapping, 3> kCards{{
    {{{0xaa, 0xdb, 0xfe, 0x35, 0, 0, 0, 0, 0, 0}}, 123456},
    {{{0xec, 0x11, 0xe6, 0x17, 0, 0, 0, 0, 0, 0}}, 123457},
    {{{0x3a, 0x46, 0x9c, 0xe1, 0, 0, 0, 0, 0, 0}}, 123458},
}};

static bool sendMeosTestPunch(const char* host, uint16_t port, uint32_t card) {
    sockaddr_in target{};
    target.sin_family = AF_INET;
    target.sin_port = htons(port);
    if (inet_pton(AF_INET, host, &target.sin_addr) != 1) {
        std::cerr << "MeOS: expected IPv4 address\n";
        return false;
    }
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { perror("MeOS socket"); return false; }
    const auto fail = [fd](const char* operation) {
        perror(operation);
        close(fd);
        return false;
    };
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
        return fail("MeOS nonblocking");
    if (connect(fd, reinterpret_cast<sockaddr*>(&target), sizeof(target)) < 0) {
        if (errno != EINPROGRESS) return fail("MeOS connect");
        pollfd pending{fd, POLLOUT, 0};
        const int ready = poll(&pending, 1, 2000);
        if (ready <= 0) {
            if (ready == 0) errno = ETIMEDOUT;
            return fail("MeOS connect wait");
        }
        int error = 0;
        socklen_t length = sizeof(error);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) < 0)
            return fail("MeOS connect status");
        if (error) { errno = error; return fail("MeOS connect"); }
    }
    if (fcntl(fd, F_SETFL, flags) < 0) return fail("MeOS blocking");
    timeval timeout{2, 0};
    if (setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) < 0)
        return fail("MeOS send timeout");

    std::array<uint8_t, 15> packet{};
    const auto put = [&packet](std::size_t offset, uint32_t value, unsigned bytes) {
        for (unsigned i = 0; i < bytes; ++i)
            packet[offset + i] = static_cast<uint8_t>(value >> (8 * i));
    };
    put(1, kTestControl, 2);
    put(3, card, 4);
    put(11, kTestTimeTenths, 4);
    std::size_t sent = 0;
    while (sent < packet.size()) {
        const ssize_t count = send(fd, packet.data() + sent,
                                   packet.size() - sent, MSG_NOSIGNAL);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            if (count == 0) errno = EPIPE;
            return fail("MeOS send (delivery may be partial; no automatic retry)");
        }
        sent += static_cast<std::size_t>(count);
    }
    close(fd);
    std::cout << "MeOS TCP: sent 15 bytes; TEST card=" << card
              << " control=31 time=10:05:30. "
                 "Check receipt in MeOS (no application ACK read)." << std::endl;
    return true;
}

int main(int argc, char* argv[]) {
    // Existing UDP-only invocation remains supported.
    const bool testOnly = argc > 1 && std::string(argv[1]) == "--meos-test";
    const bool bridge = argc > 2 && std::string(argv[2]) == "--meos";
    if ((testOnly && argc != 4) || (bridge && argc != 5) ||
        (!testOnly && !bridge && argc > 2) ||
        (argc > 1 && std::string(argv[1]) == "--help")) {
        std::cout << "Usage:\n  receiver [base-ip]\n"
                     "  receiver --meos-test meos-ip port\n"
                     "  receiver base-ip --meos meos-ip port\n"
                     "MeOS modes send TEST card 123456, control 31, time 10:05:30.\n"
                     "Bridge maps three known RFID UIDs to card numbers; unknown and TEST packets are skipped.\n";
        return argc > 1 && std::string(argv[1]) == "--help" ? 0 : 1;
    }
    const char* meosIp = testOnly ? argv[2] : (bridge ? argv[3] : nullptr);
    uint16_t meosPort = 0;
    if (testOnly || bridge) {
        char* end = nullptr;
        const char* value = testOnly ? argv[3] : argv[4];
        const long port = std::strtol(value, &end, 10);
        in_addr address{};
        if (*value == '\0' || *end != '\0' || port < 1 || port > 65535 ||
            inet_pton(AF_INET, meosIp, &address) != 1) {
            std::cerr << "Invalid MeOS IPv4 address or port\n";
            return 1;
        }
        meosPort = static_cast<uint16_t>(port);
    }
    if (testOnly) return sendMeosTestPunch(meosIp, meosPort, 123456) ? 0 : 1;
    const char* baseIp = argc > 1 ? argv[1] : "192.168.4.1";

    sockaddr_in base{};
    base.sin_family = AF_INET;
    base.sin_port = htons(1488);

    if (inet_pton(AF_INET, baseIp, &base.sin_addr) != 1) {
        std::cerr << "Некорректный IPv4-адрес базы\n";
        return 1;
    }

    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        perror("socket");
        return 1;
    }

    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    local.sin_port = htons(6767);

    if (bind(fd, reinterpret_cast<sockaddr*>(&local), sizeof(local)) < 0) {
        perror("bind");
        close(fd);
        return 1;
    }

    using Clock = std::chrono::steady_clock;
    auto nextRegistration = Clock::now();

    std::cout << "База: " << baseIp
              << ", приём на UDP-порту 6767\n";

    for (;;) {
        const auto now = Clock::now();

        if (now >= nextRegistration) {
            const uint8_t registration = 0x01;

            if (sendto(fd, &registration, sizeof(registration), 0,
                       reinterpret_cast<const sockaddr*>(&base),
                       sizeof(base)) < 0) {
                perror("sendto");
            }

            nextRegistration = now + std::chrono::seconds(5);
        }

        pollfd descriptor{fd, POLLIN, 0};
        const int ready = poll(&descriptor, 1, 1000);

        if (ready < 0) {
            if (errno == EINTR) continue;
            perror("poll");
            break;
        }
        if (ready == 0) continue;

        if (!(descriptor.revents & POLLIN)) {
            std::cerr << "Ошибка UDP-сокета\n";
            break;
        }

        // Буфер больше ожидаемого пакета, чтобы заметить лишние байты.
        std::array<uint8_t, 2048> buffer{};
        sockaddr_in sender{};
        socklen_t senderSize = sizeof(sender);

        const ssize_t size = recvfrom(
            fd, buffer.data(), buffer.size(), 0,
            reinterpret_cast<sockaddr*>(&sender), &senderSize);

        if (size < 0) {
            if (errno == EINTR) continue;
            perror("recvfrom");
            break;
        }

        if (sender.sin_addr.s_addr != base.sin_addr.s_addr) continue;

        if (size != 12) {
            std::cerr << "Неверный размер пакета: " << size << '\n';
            continue;
        }

        // Первые 10 байт — UID; последние два — время, little-endian.
        const uint16_t eventTime =
            static_cast<uint16_t>(buffer[10]) |
            (static_cast<uint16_t>(buffer[11]) << 8);

        std::cout << "UID: ";
        for (std::size_t i = 0; i < 10; ++i) {
            if (i != 0) std::cout << ':';
            std::cout << std::hex << std::setfill('0')
                      << std::setw(2) << static_cast<unsigned>(buffer[i]);
        }

        std::cout << std::dec << ", время: " << eventTime << std::endl;
        const std::array<uint8_t, 10> testUid{
            0x54, 0x45, 0x53, 0x54, 0, 1, 2, 3, 4, 5};
        if (bridge && std::equal(testUid.begin(), testUid.end(), buffer.begin())) {
            std::cout << "Skipping base TEST generator packet\n";
        } else if (bridge) {
            const auto card = std::find_if(kCards.begin(), kCards.end(),
                [&buffer](const CardMapping& entry) {
                    return std::equal(entry.uid.begin(), entry.uid.end(), buffer.begin());
                });
            if (card == kCards.end()) {
                std::cout << "Unknown RFID UID; skipped MeOS export\n";
            } else if (!sendMeosTestPunch(meosIp, meosPort, card->meosCard)) {
                std::cerr << "MeOS test punch failed; UDP reception continues\n";
            }
        }
    }

    close(fd);
    return 1;
}
