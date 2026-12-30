#pragma once
// winsock2.h MUST be included before any header that might drag in windows.h
// (UE4SS headers eventually do). Keep this include first in dllmain.cpp too.
// NOMINMAX is required: without it, windows.h #defines max/min as macros,
// which breaks every std::numeric_limits<T>::max() call inside UE4SS's headers.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")

#include <functional>
#include <atomic>
#include <thread>
#include "JsonMini.hpp"

class TcpBridge
{
public:
    using Handler = std::function<JsonValue(const JsonValue&)>;

    TcpBridge(unsigned short port, Handler handler);
    ~TcpBridge();

    bool Start();
    void Stop();

private:
    void ServerLoop();
    void ClientLoop(SOCKET clientSocket);

    unsigned short m_port;
    Handler m_handler;
    std::atomic<bool> m_running{false};
    SOCKET m_listenSocket = INVALID_SOCKET;
    std::thread m_serverThread;
};