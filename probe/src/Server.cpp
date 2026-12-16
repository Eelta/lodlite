#include "Server.h"

#include <winsock2.h>
#include <ws2tcpip.h>

namespace Probe
{
	namespace
	{
		struct Request
		{
			std::string                line;
			std::promise<std::string>  reply;
		};

		std::mutex                                  g_lock;
		std::deque<std::shared_ptr<Request>>        g_queue;
		Handler                                     g_handler;

		std::string Submit(std::string a_line)
		{
			auto request = std::make_shared<Request>();
			request->line = std::move(a_line);
			auto reply = request->reply.get_future();
			{
				std::scoped_lock lock(g_lock);
				g_queue.push_back(request);
			}
			// The main loop stops during loading screens; a request is answered once it runs again.
			if (reply.wait_for(std::chrono::seconds(60)) != std::future_status::ready) {
				return R"({"error":"timeout: the main loop did not run the command within 60 s"})";
			}
			return reply.get();
		}

		void Serve(SOCKET a_client)
		{
			std::string pending;
			char        buffer[4096];
			for (;;) {
				const int got = recv(a_client, buffer, sizeof(buffer), 0);
				if (got <= 0) {
					break;
				}
				pending.append(buffer, static_cast<std::size_t>(got));
				for (auto end = pending.find('\n'); end != std::string::npos; end = pending.find('\n')) {
					std::string line = pending.substr(0, end);
					pending.erase(0, end + 1);
					if (!line.empty() && line.back() == '\r') {
						line.pop_back();
					}
					if (line.empty()) {
						continue;
					}
					std::string out = Submit(std::move(line));
					out.push_back('\n');
					for (std::size_t sent = 0; sent < out.size();) {
						const int n = send(a_client, out.data() + sent, static_cast<int>(out.size() - sent), 0);
						if (n <= 0) {
							return;
						}
						sent += static_cast<std::size_t>(n);
					}
				}
			}
		}

		void Listen(std::uint16_t a_port)
		{
			WSADATA wsa{};
			if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
				logger::error("WSAStartup failed");
				return;
			}
			SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
			sockaddr_in address{};
			address.sin_family = AF_INET;
			address.sin_port = htons(a_port);
			address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			if (listener == INVALID_SOCKET || bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || listen(listener, 4) != 0) {
				logger::error("cannot listen on 127.0.0.1:{} ({})", a_port, WSAGetLastError());
				return;
			}
			logger::info("listening on 127.0.0.1:{}", a_port);
			for (;;) {
				SOCKET client = accept(listener, nullptr, nullptr);
				if (client == INVALID_SOCKET) {
					continue;
				}
				std::thread([client] {
					Serve(client);
					closesocket(client);
				}).detach();
			}
		}
	}

	void StartServer(std::uint16_t a_port, Handler a_handler)
	{
		g_handler = std::move(a_handler);
		std::thread(Listen, a_port).detach();
	}

	void Drain()
	{
		std::deque<std::shared_ptr<Request>> work;
		{
			std::scoped_lock lock(g_lock);
			work.swap(g_queue);
		}
		for (auto& request : work) {
			std::string out;
			try {
				out = g_handler(request->line);
			} catch (const std::exception& e) {
				out = json{ { "error", e.what() } }.dump();
			}
			request->reply.set_value(std::move(out));
		}
	}
}
