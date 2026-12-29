// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Remote control: a running Pictur takes requests from one program at a time on a local TCP port (127.0.0.1 only,
// and only when started with --remote). Requests and replies are JSON, one per line. `pictur --mcp` (McpBridge)
// is the program that talks to it, for Claude.

#include <cstdint>
#include <string>
#include <vector>

namespace pictur::remote {

// The port: $PICTUR_REMOTE_PORT, else 47215.
int Port();

// Pictur's side: polled once a frame, never waiting.
class Server {
public:
    Server() = default;
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    bool Start(int port); // false when the port cannot be had (another Pictur has it)
    // The requests that have arrived in full since the last call. A new connection replaces the last one.
    std::vector<std::string> Poll();
    void Send(const std::string& line); // a reply (the newline is added)

private:
    void CloseClient();
    intptr_t listen_ = -1, client_ = -1;
    std::string buffer_;
};

// The other side: waits for each reply.
class Client {
public:
    Client() = default;
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    bool Connect(int port);
    bool Connected() const { return socket_ != -1; }
    void Close();
    // Sends a request and waits for its reply line; false when the connection is lost.
    bool Request(const std::string& line, std::string& reply);

private:
    intptr_t socket_ = -1;
    std::string buffer_;
};

} // namespace pictur::remote
