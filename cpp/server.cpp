// SDSU Wayfinder HTTP server: sockets + a fixed worker pool.
// Request handling itself lives in include/server_core.hpp.
#include "include/server_core.hpp"

#include <algorithm>
#include <iostream>
#include <sstream>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX  // keep windows.h from defining min/max macros
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "Ws2_32.lib")
using socket_type = SOCKET;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_type = int;
#endif

namespace {

using wayfinder::Graph;
using wayfinder::server::HttpResponse;
using wayfinder::server::ServerState;

void close_socket(socket_type socket) {
#ifdef _WIN32
    closesocket(socket);
#else
    close(socket);
#endif
}
void send_all(socket_type client, const std::string& data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
#ifdef _WIN32
        const int count = ::send(client, data.data() + sent, static_cast<int>(data.size() - sent), 0);
#else
        const int count = static_cast<int>(::send(client, data.data() + sent, data.size() - sent, 0));
#endif
        if (count <= 0) return;
        sent += static_cast<std::size_t>(count);
    }
}
void respond(socket_type client, const HttpResponse& reply) {
    const int status = reply.status;
    const std::string reason = status == 200 ? "OK" : status == 400 ? "Bad Request" : status == 404 ? "Not Found"
        : status == 405 ? "Method Not Allowed" : status == 503 ? "Service Unavailable" : "Internal Server Error";
    std::ostringstream headers;
    headers << "HTTP/1.1 " << status << " " << reason << "\r\n"
            << "Content-Type: " << reply.content_type << "\r\n"
            << "Content-Length: " << reply.body.size() << "\r\n"
            << "Access-Control-Allow-Origin: *\r\n"
            << "Cache-Control: no-store\r\nConnection: close\r\n\r\n";
    send_all(client, headers.str() + reply.body);
}

void handle_client(socket_type client, ServerState& state) {
    char buffer[65536]{};
#ifdef _WIN32
    const int length = recv(client, buffer, sizeof(buffer) - 1, 0);
#else
    const int length = static_cast<int>(recv(client, buffer, sizeof(buffer) - 1, 0));
#endif
    if (length > 0) respond(client, wayfinder::server::handle_request(state, std::string(buffer, static_cast<std::size_t>(length))));
    close_socket(client);
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 2;
#endif
    try {
        const auto project_root = wayfinder::project_root_from_executable(argv[0]);
        std::string graph_file = (project_root / "backend" / "sdsu_campus_graph.json").string();
        std::string frontend_dir = (project_root / "frontend").string();
        std::string host = "127.0.0.1";
        int port = 8000;
        for (int i = 1; i < argc; ++i) {
            const std::string argument = argv[i];
            if (argument == "--graph" && i + 1 < argc) graph_file = argv[++i];
            else if (argument == "--frontend" && i + 1 < argc) frontend_dir = argv[++i];
            else if (argument == "--host" && i + 1 < argc) host = argv[++i];
            else if (argument == "--port" && i + 1 < argc) {
                try { port = std::stoi(argv[++i]); } catch (const std::exception&) { port = -1; }
                if (port < 1 || port > 65535) throw std::invalid_argument("--port must be a number from 1 to 65535.");
            }
            else throw std::invalid_argument("unknown or incomplete option '" + argument + "' (use --graph, --frontend, --host, --port)");
        }
        Graph graph;
        graph.load(graph_file);
        const std::size_t worker_count = std::clamp<std::size_t>(std::thread::hardware_concurrency(), 2, 8);
        ServerState state(graph, std::filesystem::path(frontend_dir), worker_count);
        // FIFO queue of accepted connections waiting for a worker.
        wayfinder::WorkQueue<socket_type> pending(128);
        state.queued_connections = [&pending] { return pending.size(); };

        socket_type server = ::socket(AF_INET, SOCK_STREAM, 0);
#ifdef _WIN32
        if (server == INVALID_SOCKET) throw std::runtime_error("socket() failed");
#else
        if (server < 0) throw std::runtime_error("socket() failed");
#endif
        int reuse = 1;
        setsockopt(server, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(static_cast<unsigned short>(port));
        address.sin_addr.s_addr = host == "0.0.0.0" ? htonl(INADDR_ANY) : inet_addr(host.c_str());
        if (bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0) throw std::runtime_error("bind() failed: is port " + std::to_string(port) + " already in use?");
        if (listen(server, 32) < 0) throw std::runtime_error("listen() failed");

        // Fixed pool of worker threads. Each one takes the oldest waiting
        // connection from the FIFO queue, answers it, and goes back for more.
        std::vector<std::thread> workers;
        for (std::size_t i = 0; i < worker_count; ++i) {
            workers.emplace_back([&state, &pending] {
                socket_type client{};
                while (pending.pop(client)) {
                    try { handle_client(client, state); } catch (...) { close_socket(client); }
                }
            });
        }
        std::cout << "SDSU Wayfinder C++ server on http://" << host << ":" << port
                  << " (" << worker_count << " workers, " << state.search.keys().size() << " search keys)\n" << std::flush;
        while (true) {
            sockaddr_in client_address{};
#ifdef _WIN32
            int length = sizeof(client_address);
#else
            socklen_t length = sizeof(client_address);
#endif
            socket_type client = accept(server, reinterpret_cast<sockaddr*>(&client_address), &length);
#ifdef _WIN32
            if (client == INVALID_SOCKET) continue;
#else
            if (client < 0) continue;
#endif
            if (!pending.try_push(client)) {
                // Queue full: refuse politely instead of piling up threads.
                respond(client, wayfinder::server::json_error(503, "Server busy, please retry."));
                close_socket(client);
            }
        }
    } catch (const std::exception& error) {
        std::cerr << "wayfinder_server: " << error.what() << "\n";
#ifdef _WIN32
        WSACleanup();
#endif
        return 2;
    }
}
