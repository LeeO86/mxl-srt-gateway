#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace srtgw
{
struct HttpRequest
{
    std::string method;
    std::string path;
    std::string query;
    std::string body;
    std::vector<std::pair<std::string, std::string>> headers;
    [[nodiscard]] std::string header(std::string const& name) const;
};

struct HttpResponse
{
    int status = 200;
    std::string contentType = "application/json; charset=utf-8";
    std::string body;
    std::vector<std::pair<std::string, std::string>> headers;
};

using HttpHandler = std::function<HttpResponse(HttpRequest const&)>;

class HttpServer
{
public:
    HttpServer();
    ~HttpServer();

    void setHandler(HttpHandler handler);
    bool start(int port);
    void stop();
    [[nodiscard]] int port() const;
    void broadcast(std::string const& text);

private:
    struct WsClient;
    void acceptLoop();
    void handle(int fd);
    void serveWebSocket(WsClient& client);
    // recv() that notes when the client last sent something.
    long receive(int fd, char* buffer, std::size_t size);
    std::string readHeaders(int fd);
    void makeRoom();
    void setUse(int fd, int use);
    void closeConnection(int fd);

    HttpHandler handler_;
    int port_ = 0;
    int listenFd_ = -1;
    std::atomic<bool> running_{false};
    std::thread thread_;
    std::mutex clientsMu_;
    std::vector<std::shared_ptr<WsClient>> clients_;
    // Every open connection. Only its own thread closes the socket, after it left this map.
    struct Connection
    {
        int use = 0;
        std::chrono::steady_clock::time_point lastData;
    };
    std::mutex connectionsMu_;
    std::map<int, Connection> connections_;
};
} // namespace srtgw
