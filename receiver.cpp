#include <arpa/inet.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <iomanip>
#include <iostream>

int main(int argc, char* argv[]) {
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
    }

    close(fd);
    return 1;
}
