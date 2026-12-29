// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "app/Remote.hpp"

#include <cstdlib>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using Socket = SOCKET;
#define PICTUR_BAD_SOCKET INVALID_SOCKET
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using Socket = int;
#define PICTUR_BAD_SOCKET (-1)
#endif

namespace pictur::remote {

namespace {

bool InitSockets()
{
#ifdef _WIN32
    static const bool ok = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return ok;
#else
    return true;
#endif
}

Socket S(intptr_t s)
{
    return static_cast<Socket>(s);
}

void CloseSocket(intptr_t s)
{
#ifdef _WIN32
    closesocket(S(s));
#else
    close(S(s));
#endif
}

// Whether the socket can be read (or accepted from) without waiting.
bool Readable(intptr_t s)
{
    fd_set set;
    FD_ZERO(&set);
    FD_SET(S(s), &set);
    timeval none{0, 0};
    return select(int(S(s)) + 1, &set, nullptr, nullptr, &none) > 0;
}

bool SendAll(intptr_t s, const std::string& data)
{
    size_t sent = 0;
    while (sent < data.size()) {
#ifdef _WIN32
        const int n = send(S(s), data.data() + sent, int(data.size() - sent), 0);
#else
        const ssize_t n = send(S(s), data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
#endif
        if (n <= 0)
            return false;
        sent += size_t(n);
    }
    return true;
}

sockaddr_in Loopback(int port)
{
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(uint16_t(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return addr;
}

} // namespace

int Port()
{
    if (const char* env = std::getenv("PICTUR_REMOTE_PORT"); env && std::atoi(env) > 0)
        return std::atoi(env);
    return 47215;
}

Server::~Server()
{
    CloseClient();
    if (listen_ != -1)
        CloseSocket(listen_);
}

bool Server::Start(int port)
{
    if (!InitSockets())
        return false;
    const Socket s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == PICTUR_BAD_SOCKET)
        return false;
#ifndef _WIN32
    // A port left in TIME_WAIT by the last Pictur can be had again at once.
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
#endif
    const sockaddr_in addr = Loopback(port);
    if (bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof addr) != 0 || listen(s, 2) != 0) {
        CloseSocket(intptr_t(s));
        return false;
    }
    listen_ = intptr_t(s);
    return true;
}

void Server::CloseClient()
{
    if (client_ != -1)
        CloseSocket(client_);
    client_ = -1;
    buffer_.clear();
}

std::vector<std::string> Server::Poll()
{
    std::vector<std::string> lines;
    if (listen_ == -1)
        return lines;
    if (Readable(listen_)) {
        const Socket c = accept(S(listen_), nullptr, nullptr);
        if (c != PICTUR_BAD_SOCKET) {
            CloseClient();
            client_ = intptr_t(c);
            int yes = 1;
            setsockopt(c, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&yes), sizeof yes);
        }
    }
    // What has arrived, without waiting for more.
    while (client_ != -1 && Readable(client_)) {
        char chunk[65536];
        const int n = int(recv(S(client_), chunk, sizeof chunk, 0));
        if (n <= 0) {
            CloseClient();
            break;
        }
        buffer_.append(chunk, size_t(n));
    }
    for (size_t nl; (nl = buffer_.find('\n')) != std::string::npos;) {
        std::string line = buffer_.substr(0, nl);
        buffer_.erase(0, nl + 1);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (!line.empty())
            lines.push_back(std::move(line));
    }
    return lines;
}

void Server::Send(const std::string& line)
{
    if (client_ != -1 && !SendAll(client_, line + "\n"))
        CloseClient();
}

Client::~Client()
{
    Close();
}

bool Client::Connect(int port)
{
    Close();
    if (!InitSockets())
        return false;
    const Socket s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == PICTUR_BAD_SOCKET)
        return false;
    const sockaddr_in addr = Loopback(port);
    if (connect(s, reinterpret_cast<const sockaddr*>(&addr), sizeof addr) != 0) {
        CloseSocket(intptr_t(s));
        return false;
    }
    int yes = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&yes), sizeof yes);
    socket_ = intptr_t(s);
    return true;
}

void Client::Close()
{
    if (socket_ != -1)
        CloseSocket(socket_);
    socket_ = -1;
    buffer_.clear();
}

bool Client::Request(const std::string& line, std::string& reply)
{
    if (socket_ == -1 || !SendAll(socket_, line + "\n")) {
        Close();
        return false;
    }
    while (true) {
        if (const size_t nl = buffer_.find('\n'); nl != std::string::npos) {
            reply = buffer_.substr(0, nl);
            buffer_.erase(0, nl + 1);
            return true;
        }
        char chunk[65536];
        const int n = int(recv(S(socket_), chunk, sizeof chunk, 0));
        if (n <= 0) {
            Close();
            return false;
        }
        buffer_.append(chunk, size_t(n));
    }
}

} // namespace pictur::remote
