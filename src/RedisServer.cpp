#include "../include/RedisServer.h"
#include "../include/RedisCommandHandler.h"
#include "../include/RedisDatabase.h"

#include <iostream>
#include <vector>
#include <thread>
#include <cstring>

#ifdef _WIN32
    #include <winsock2.h>
    #include <ws2tcpip.h>
    #pragma comment(lib, "ws2_32.lib")
    #define CLOSESOCKET closesocket
    #define SOCKET_TYPE SOCKET
#else
    #include <sys/socket.h>
    #include <unistd.h>
    #include <netinet/in.h>
    #include <signal.h>
    #define CLOSESOCKET close
    #define SOCKET_TYPE int
#endif

// Global pointer for signal handling
static RedisServer* globalServer = nullptr;
// In RedisServer.cpp (top)
#ifdef _WIN32
#include <windows.h>
static BOOL WINAPI ConsoleHandler(DWORD event) {
    if (event == CTRL_C_EVENT || event == CTRL_CLOSE_EVENT ||
        event == CTRL_SHUTDOWN_EVENT || event == CTRL_BREAK_EVENT) {
        if (globalServer) {
            // Request a graceful stop; do NOT ExitProcess here.
            globalServer->shutdown();
        }
        return TRUE; // handled
    }
    return FALSE;
}
#endif

// #ifndef _WIN32
// void signalHandler(int signum) {
//     if (globalServer) {
//         std::cout << "\nCaught signal " << signum << ", shutting down...\n";
//         globalServer->shutdown();
//     }
//     exit(signum);
// }
// #endif
#ifndef _WIN32
#include <atomic>
static std::atomic<bool> sigint_requested{false};

void signalHandler(int signum) {
    (void)signum;
    sigint_requested.store(true, std::memory_order_relaxed); // just set a flag
}
#endif

// void RedisServer::setupSignalHandler() {
// #ifndef _WIN32
//     signal(SIGINT, signalHandler);
// #endif
// }
void RedisServer::setupSignalHandler() {
#ifndef _WIN32
    signal(SIGINT, signalHandler);              // Linux/macOS
#else
    SetConsoleCtrlHandler(ConsoleHandler, TRUE); // Windows
#endif
}

RedisServer::RedisServer(int port) : port(port), server_socket(-1), running(true) {
    globalServer = this;
    setupSignalHandler();

#ifdef _WIN32
    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2,2), &wsaData) != 0) {
        std::cerr << "WSAStartup failed\n";
        running = false;
    }
#endif
}

// void RedisServer::shutdown() {
//     running = false;
//     if (server_socket != -1) {
//         // Before shutdown, persist the database
//         if (RedisDatabase::getInstance().dump("dump.my_rdb"))
//             std::cout << "Database Dumped to dump.my_rdb\n";
//         else 
//             std::cerr << "Error dumping database\n";
//         CLOSESOCKET(server_socket);
//     }

// #ifdef _WIN32
//     WSACleanup();
// #endif

//     std::cout << "Server Shutdown Complete!\n";
// }
void RedisServer::shutdown() {
    running = false;

    // Persist first, regardless of socket state
    if (RedisDatabase::getInstance().dump("dump.my_rdb"))
        std::cout << "Database Dumped to dump.my_rdb\n";
    else
        std::cerr << "Error dumping database\n";

    if (server_socket != -1) {
        CLOSESOCKET(server_socket);
        server_socket = -1;
    }
#ifdef _WIN32
    WSACleanup();
#endif
    std::cout << "Server Shutdown Complete!\n";
}


void RedisServer::run() {
    server_socket = socket(AF_INET, SOCK_STREAM, 0);
    if (server_socket < 0) {
        std::cerr << "Error Creating Server Socket\n";
        return;
    }

    int opt = 1;
#ifdef _WIN32
    setsockopt(server_socket, SOL_SOCKET, SO_REUSEADDR, (const char*)&opt, sizeof(opt));
#else
    setsockopt(server_socket, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif

    sockaddr_in serverAddr{};
    serverAddr.sin_family = AF_INET;
    serverAddr.sin_port = htons(port);
    serverAddr.sin_addr.s_addr = INADDR_ANY;

    if (bind(server_socket, (struct sockaddr*)&serverAddr, sizeof(serverAddr)) < 0) {
        std::cerr << "Error Binding Server Socket\n";
        return;
    }

    if (listen(server_socket, 10) < 0) {
        std::cerr << "Error Listening On Server Socket\n";
        return;
    } 

    std::cout << "Redis Server Listening On Port " << port << "\n";

    std::vector<std::thread> threads;
    RedisCommandHandler cmdHandler;


    while (running) {
        #ifndef _WIN32
        if (sigint_requested.load(std::memory_order_relaxed)) {
            running = false;
            // Unblock accept()
            if (server_socket != -1) CLOSESOCKET(server_socket);
            break;
        }
#endif
        SOCKET_TYPE client_socket = accept(server_socket, nullptr, nullptr);
        if (client_socket < 0) {
            if (running) 
                std::cerr << "Error Accepting Client Connection\n";
            break;
        }

        threads.emplace_back([client_socket, &cmdHandler](){
            char buffer[1024];
            while (true) {
                memset(buffer, 0, sizeof(buffer));
                int bytes = recv(client_socket, buffer, sizeof(buffer) - 1, 0);
                if (bytes <= 0) break;
                std::string request(buffer, bytes);
                std::string response = cmdHandler.processCommand(request);
                send(client_socket, response.c_str(), (int)response.size(), 0);
            }
            CLOSESOCKET(client_socket);
        });
    }
    
    for (auto& t : threads) {
        if (t.joinable()) t.join();
    }

    // Before shutdown, persist the database
    if (RedisDatabase::getInstance().dump("dump.my_rdb"))
        std::cout << "Database Dumped to dump.my_rdb\n";
    else 
        std::cerr << "Error dumping database\n";

}
