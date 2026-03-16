#pragma once
#include <thread>
#include <memory>

namespace httplib {
class Server;
}

namespace dune3d {

class Dune3DAppWindow;

class HttpApi {
public:
    explicit HttpApi(Dune3DAppWindow &win);
    ~HttpApi();

    void start(int port = 8080);
    void stop();

private:
    Dune3DAppWindow &m_win;
    std::unique_ptr<httplib::Server> m_server;
    std::thread m_thread;

    void setup_routes();
};

} // namespace dune3d
