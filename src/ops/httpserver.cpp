#include "ops/httpserver.hpp"

#include "util/logging.hpp"
#include "util/sha1.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <deque>
#include <exception>
#include <optional>
#include <sstream>

namespace srtgw
{
namespace
{
bool sendAll(int fd, std::string const& data)
{
    std::size_t sent = 0;
    while (sent < data.size())
    {
        auto const n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (n <= 0)
        {
            return false;
        }
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

// Open connections. Each one costs a file descriptor and a thread, so clients that connect and send
// nothing could take the probes away.
constexpr std::size_t kMaxConnections = 256;
// What a connection does; makeRoom() closes them in this order and leaves the others alone.
constexpr int kWaiting = 0; // for the client's request
constexpr int kWebSocket = 1;
constexpr int kAnswering = 2;
constexpr int kClosing = 3;

// The largest request body; a configuration document has a few kilobytes.
constexpr std::size_t kMaxBodyBytes = 1024 * 1024;

// The Content-Length header (0 without one), or nothing when it is not a plain number or too large.
std::optional<std::size_t> bodyLength(HttpRequest const& request)
{
    auto text = request.header("Content-Length");
    text.erase(0, text.find_first_not_of(" \t"));
    text.erase(text.find_last_not_of(" \t") + 1);
    std::size_t length = 0;
    auto const [end, error] = std::from_chars(text.data(), text.data() + text.size(), length);
    if (!text.empty() && (error != std::errc{} || end != text.data() + text.size() || length > kMaxBodyBytes))
    {
        return std::nullopt;
    }
    return length;
}

// A UI client that falls this far behind is dropped; its page reconnects by itself.
constexpr std::size_t kMaxQueuedFrames = 64;
constexpr std::size_t kMaxQueuedBytes = 1024 * 1024;

std::string wsFrame(std::string const& text)
{
    std::string frame;
    frame.push_back(static_cast<char>(0x81));
    auto const size = text.size();
    if (size < 126)
    {
        frame.push_back(static_cast<char>(size));
    }
    else if (size < 65536)
    {
        frame.push_back(126);
        frame.push_back(static_cast<char>((size >> 8) & 0xff));
        frame.push_back(static_cast<char>(size & 0xff));
    }
    else
    {
        frame.push_back(127);
        for (int shift = 56; shift >= 0; shift -= 8)
        {
            frame.push_back(static_cast<char>((static_cast<unsigned long long>(size) >> shift) & 0xff));
        }
    }
    frame += text;
    return frame;
}

std::string peerOf(int fd)
{
    sockaddr_in addr{};
    socklen_t length = sizeof(addr);
    if (::getpeername(fd, reinterpret_cast<sockaddr*>(&addr), &length) != 0)
    {
        return "-";
    }
    char ip[INET_ADDRSTRLEN] = {};
    ::inet_ntop(AF_INET, &addr.sin_addr, ip, sizeof(ip));
    return std::string(ip) + ":" + std::to_string(ntohs(addr.sin_port));
}
} // namespace

// One UI client of /api/v1/events. broadcast() only appends frames to `out` (under clientsMu_);
// the client's own thread sends them without blocking and never while holding the lock. Before,
// broadcast() sent to every client itself while holding the lock, so one client that read slowly
// or not at all (a sleeping laptop, a frozen tab) stopped the updates of all clients and the
// shutdown waited for it.
struct HttpServer::WsClient
{
    int fd = -1;
    std::string peer;
    std::deque<std::string> out;
    std::size_t queuedBytes = 0;
    bool tooSlow = false;
};

std::string HttpRequest::header(std::string const& name) const
{
    for (auto const& item : headers)
    {
        if (item.first.size() == name.size())
        {
            bool same = true;
            for (std::size_t i = 0; i < name.size(); ++i)
            {
                char a = item.first[i];
                char b = name[i];
                if (a >= 'A' && a <= 'Z')
                {
                    a = static_cast<char>(a - 'A' + 'a');
                }
                if (b >= 'A' && b <= 'Z')
                {
                    b = static_cast<char>(b - 'A' + 'a');
                }
                if (a != b)
                {
                    same = false;
                    break;
                }
            }
            if (same)
            {
                return item.second;
            }
        }
    }
    return {};
}

HttpServer::HttpServer() = default;

HttpServer::~HttpServer()
{
    stop();
}

void HttpServer::setHandler(HttpHandler handler)
{
    handler_ = std::move(handler);
}

bool HttpServer::start(int port)
{
    listenFd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listenFd_ < 0)
    {
        return false;
    }
    int const yes = 1;
    ::setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (::bind(listenFd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || ::listen(listenFd_, 64) != 0)
    {
        ::close(listenFd_);
        listenFd_ = -1;
        return false;
    }
    sockaddr_in bound{};
    socklen_t length = sizeof(bound);
    ::getsockname(listenFd_, reinterpret_cast<sockaddr*>(&bound), &length);
    port_ = ntohs(bound.sin_port);
    running_.store(true);
    thread_ = std::thread([this] { acceptLoop(); });
    return true;
}

void HttpServer::stop()
{
    running_.store(false);
    if (listenFd_ >= 0)
    {
        ::shutdown(listenFd_, SHUT_RDWR);
        ::close(listenFd_);
        listenFd_ = -1;
    }
    if (thread_.joinable())
    {
        thread_.join();
    }
    // Wakes the threads that wait for a client; each closes its own socket. They use this object, so
    // they get up to 1 s to end.
    for (int i = 0; i < 100; ++i)
    {
        {
            std::lock_guard const lock{connectionsMu_};
            if (connections_.empty())
            {
                break;
            }
            for (auto& item : connections_)
            {
                if (item.second.use <= kWebSocket)
                {
                    item.second.use = kClosing;
                    ::shutdown(item.first, SHUT_RDWR);
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

int HttpServer::port() const
{
    return port_;
}

void HttpServer::broadcast(std::string const& text)
{
    auto const frame = wsFrame(text);
    std::lock_guard const lock{clientsMu_};
    for (auto const& client : clients_)
    {
        if (client->tooSlow)
        {
            continue;
        }
        if (client->out.size() >= kMaxQueuedFrames || client->queuedBytes + frame.size() > kMaxQueuedBytes)
        {
            client->tooSlow = true; // its thread logs it and closes the connection
            continue;
        }
        client->out.push_back(frame);
        client->queuedBytes += frame.size();
    }
}

void HttpServer::serveWebSocket(WsClient& client)
{
    ::fcntl(client.fd, F_SETFL, ::fcntl(client.fd, F_GETFL) | O_NONBLOCK);
    std::string sending; // the frame being sent; only this thread touches it
    std::size_t offset = 0;
    while (running_.load())
    {
        {
            std::lock_guard const lock{clientsMu_};
            if (client.tooSlow)
            {
                log::warn("ui_client_dropped", {{"peer", client.peer}, {"reason", "too slow: updates kept piling up"}});
                return;
            }
            if (sending.empty() && !client.out.empty())
            {
                sending = std::move(client.out.front());
                client.out.pop_front();
                client.queuedBytes -= sending.size();
                offset = 0;
            }
        }
        // Wait at most 50 ms for the page to send something or for room to send; new frames
        // are picked up on the next round.
        pollfd ready{};
        ready.fd = client.fd;
        ready.events = static_cast<short>(POLLIN | (sending.empty() ? 0 : POLLOUT));
        if (::poll(&ready, 1, 50) < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            return;
        }
        if ((ready.revents & (POLLERR | POLLNVAL)) != 0)
        {
            return;
        }
        if ((ready.revents & (POLLIN | POLLHUP)) != 0)
        {
            char buf[256];
            auto const n = ::recv(client.fd, buf, sizeof(buf), 0);
            if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
            {
                return; // closed by the page
            }
        }
        if (!sending.empty() && (ready.revents & POLLOUT) != 0)
        {
            auto const n = ::send(client.fd, sending.data() + offset, sending.size() - offset, MSG_NOSIGNAL);
            if (n < 0)
            {
                if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
                {
                    return;
                }
            }
            else
            {
                offset += static_cast<std::size_t>(n);
                if (offset == sending.size())
                {
                    sending.clear();
                }
            }
        }
    }
}

long HttpServer::receive(int fd, char* buffer, std::size_t size)
{
    auto const n = ::recv(fd, buffer, size, 0);
    std::lock_guard const lock{connectionsMu_};
    connections_[fd].lastData = std::chrono::steady_clock::now();
    return n;
}

std::string HttpServer::readHeaders(int fd)
{
    std::string data;
    char buf[2048];
    while (data.find("\r\n\r\n") == std::string::npos && data.size() < 1024 * 1024)
    {
        auto const n = receive(fd, buf, sizeof(buf));
        if (n <= 0)
        {
            break;
        }
        data.append(buf, buf + n);
    }
    return data;
}

// Closes the quietest connection when there are too many: one that waits for its request before a
// WebSocket, and never one that gets its answer.
void HttpServer::makeRoom()
{
    std::lock_guard const lock{connectionsMu_};
    std::size_t open = 0;
    auto quietest = connections_.end();
    for (auto it = connections_.begin(); it != connections_.end(); ++it)
    {
        open += it->second.use != kClosing ? 1 : 0;
        if (it->second.use <= kWebSocket && (quietest == connections_.end() || std::pair(it->second.use, it->second.lastData) <
                                                                                   std::pair(quietest->second.use, quietest->second.lastData)))
        {
            quietest = it;
        }
    }
    if (open >= kMaxConnections && quietest != connections_.end())
    {
        quietest->second.use = kClosing;
        ::shutdown(quietest->first, SHUT_RDWR); // wakes its thread, which closes it
    }
}

void HttpServer::setUse(int fd, int use)
{
    std::lock_guard const lock{connectionsMu_};
    auto& connection = connections_[fd];
    connection.use = connection.use == kClosing ? kClosing : use;
}

void HttpServer::closeConnection(int fd)
{
    std::lock_guard const lock{connectionsMu_};
    connections_.erase(fd);
    ::close(fd);
}

void HttpServer::acceptLoop()
{
    while (running_.load())
    {
        pollfd ready{};
        ready.fd = listenFd_;
        ready.events = POLLIN;
        if (::poll(&ready, 1, 200) <= 0)
        {
            continue;
        }
        int const fd = ::accept(listenFd_, nullptr, nullptr);
        if (fd < 0)
        {
            // No file descriptor left: poll() says "ready" at once, so wait a little.
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            continue;
        }
        makeRoom();
        {
            std::lock_guard const lock{connectionsMu_};
            connections_[fd] = {kWaiting, std::chrono::steady_clock::now()};
        }
        // Normal replies: a client that does not take the reply within 2 s is given up.
        timeval timeout{};
        timeout.tv_sec = 2;
        ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
        std::thread(&HttpServer::handle, this, fd).detach();
    }
}

void HttpServer::handle(int fd)
{
    auto const raw = readHeaders(fd);
    auto const split = raw.find("\r\n\r\n");
    if (split == std::string::npos)
    {
        closeConnection(fd);
        return;
    }
    std::string const head = raw.substr(0, split);
    std::string body = raw.substr(split + 4);
    std::istringstream lines(head);
    std::string requestLine;
    std::getline(lines, requestLine);
    if (!requestLine.empty() && requestLine.back() == '\r')
    {
        requestLine.pop_back();
    }
    HttpRequest request;
    std::istringstream requestStream(requestLine);
    std::string target;
    requestStream >> request.method >> target;
    auto const query = target.find('?');
    if (query == std::string::npos)
    {
        request.path = target;
    }
    else
    {
        request.path = target.substr(0, query);
        request.query = target.substr(query + 1);
    }
    std::string line;
    while (std::getline(lines, line))
    {
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }
        auto const colon = line.find(':');
        if (colon == std::string::npos)
        {
            continue;
        }
        auto name = line.substr(0, colon);
        auto value = line.substr(colon + 1);
        if (!value.empty() && value.front() == ' ')
        {
            value.erase(value.begin());
        }
        request.headers.emplace_back(name, value);
    }
    auto const contentLength = bodyLength(request);
    if (!contentLength)
    {
        std::string const text = "{\"error\":\"bad Content-Length or body above 1 MiB\"}";
        sendAll(fd, "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json; charset=utf-8\r\nContent-Length: " +
                        std::to_string(text.size()) + "\r\nConnection: close\r\n\r\n" + text);
        closeConnection(fd);
        return;
    }
    while (body.size() < *contentLength)
    {
        char buf[4096];
        auto const n = receive(fd, buf, sizeof(buf));
        if (n <= 0)
        {
            break;
        }
        body.append(buf, buf + n);
    }
    if (*contentLength > 0 && body.size() > *contentLength)
    {
        body.resize(*contentLength);
    }
    request.body = std::move(body);
    setUse(fd, kAnswering);

    auto const upgrade = request.header("Upgrade");
    if (request.path == "/api/v1/events" && (upgrade == "websocket" || upgrade == "WebSocket"))
    {
        auto const key = request.header("Sec-WebSocket-Key");
        auto const accept = base64Encode(sha1(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").data(), 20);
        std::string response = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + accept + "\r\n\r\n";
        if (!sendAll(fd, response))
        {
            closeConnection(fd);
            return;
        }
        auto client = std::make_shared<WsClient>();
        client->fd = fd;
        client->peer = peerOf(fd);
        {
            std::lock_guard const lock{clientsMu_};
            clients_.push_back(client);
        }
        setUse(fd, kWebSocket);
        serveWebSocket(*client);
        {
            std::lock_guard const lock{clientsMu_};
            clients_.erase(std::remove(clients_.begin(), clients_.end(), client), clients_.end());
        }
        closeConnection(fd);
        return;
    }

    HttpResponse response{404, "text/plain", "not found", {}};
    try
    {
        if (handler_)
        {
            response = handler_(request);
        }
    }
    catch (std::exception const& ex)
    {
        // This thread has nobody above it: an exception that leaves it ends the process.
        log::error("http_request_failed", {{"path", request.path}, {"error", ex.what()}});
        response = HttpResponse{500, "application/json; charset=utf-8", "{\"error\":\"internal error\"}", {}};
    }
    std::ostringstream out;
    char const* reason = "OK";
    if (response.status == 400)
    {
        reason = "Bad Request";
    }
    else if (response.status == 404)
    {
        reason = "Not Found";
    }
    else if (response.status == 405)
    {
        reason = "Method Not Allowed";
    }
    else if (response.status == 500)
    {
        reason = "Internal Server Error";
    }
    else if (response.status == 503)
    {
        reason = "Service Unavailable";
    }
    out << "HTTP/1.1 " << response.status << " " << reason << "\r\n";
    out << "Content-Type: " << response.contentType << "\r\n";
    out << "Content-Length: " << response.body.size() << "\r\n";
    out << "Connection: close\r\n";
    for (auto const& header : response.headers)
    {
        out << header.first << ": " << header.second << "\r\n";
    }
    out << "\r\n";
    sendAll(fd, out.str());
    sendAll(fd, response.body);
    closeConnection(fd);
}
} // namespace srtgw
