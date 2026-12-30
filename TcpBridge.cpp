#include "TcpBridge.hpp"
#include <vector>

TcpBridge::TcpBridge(unsigned short port, Handler handler)
    : m_port(port), m_handler(std::move(handler))
{
}

TcpBridge::~TcpBridge()
{
    Stop();
}

bool TcpBridge::Start()
{
    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0)
        return false;

    m_listenSocket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (m_listenSocket == INVALID_SOCKET)
    {
        WSACleanup();
        return false;
    }

    // Local-only. Do NOT bind 0.0.0.0 unless you want this reachable over LAN.
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(m_port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    if (bind(m_listenSocket, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR ||
        listen(m_listenSocket, SOMAXCONN) == SOCKET_ERROR)
    {
        closesocket(m_listenSocket);
        WSACleanup();
        return false;
    }

    m_running = true;
    m_serverThread = std::thread(&TcpBridge::ServerLoop, this);
    return true;
}

void TcpBridge::Stop()
{
    if (!m_running.exchange(false))
        return;

    if (m_listenSocket != INVALID_SOCKET)
    {
        closesocket(m_listenSocket); // unblocks accept()
        m_listenSocket = INVALID_SOCKET;
    }
    if (m_serverThread.joinable())
        m_serverThread.join();

    WSACleanup();
}

void TcpBridge::ServerLoop()
{
    while (m_running)
    {
        SOCKET client = accept(m_listenSocket, nullptr, nullptr);
        if (client == INVALID_SOCKET)
            break; // listen socket was closed by Stop()

        std::thread(&TcpBridge::ClientLoop, this, client).detach();
    }
}

void TcpBridge::ClientLoop(SOCKET clientSocket)
{
    std::string buffer;
    char recvBuf[4096];

    while (m_running)
    {
        int n = recv(clientSocket, recvBuf, sizeof(recvBuf), 0);
        if (n <= 0)
            break;

        buffer.append(recvBuf, n);

        size_t newlinePos;
        while ((newlinePos = buffer.find('\n')) != std::string::npos)
        {
            std::string line = buffer.substr(0, newlinePos);
            buffer.erase(0, newlinePos + 1);
            if (line.empty())
                continue;

            JsonValue response;
            try
            {
                JsonValue request = JsonParser::Parse(line);
                response = m_handler(request);
            }
            catch (const std::exception& e)
            {
                response = JsonValue::MakeObject();
                response["ok"] = JsonValue::MakeBool(false);
                response["error"] = JsonValue::MakeString(e.what());
            }

            std::string out = response.Dump() + "\n";
            send(clientSocket, out.c_str(), (int)out.size(), 0);
        }
    }

    closesocket(clientSocket);
}