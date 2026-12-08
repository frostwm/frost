#include "frost/ipc.hpp"
#include "frost/ipc/protocol.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>

namespace frost::ipc {

    namespace {

        using nlohmann::json;

        class TempSocketDir {
        public:
            TempSocketDir() {
                std::string tmpl = (std::filesystem::temp_directory_path() / "frost-ipc-test-XXXXXX").string();
                if (char* created = mkdtemp(tmpl.data())) {
                    m_dir = created;
                }
            }

            ~TempSocketDir() {
                if (!m_dir.empty()) {
                    std::error_code ec;
                    std::filesystem::remove_all(m_dir, ec);
                }
            }

            TempSocketDir(const TempSocketDir&) = delete;
            TempSocketDir& operator=(const TempSocketDir&) = delete;

            [[nodiscard]] std::filesystem::path socket_path(std::string_view name = "test.sock") const {
                return m_dir.empty() ? std::filesystem::path{} : m_dir / name;
            }

        private:
            std::filesystem::path m_dir;
        };

        struct EventLoop {
            wl_event_loop* raw = wl_event_loop_create();

            EventLoop() = default;
            ~EventLoop() {
                if (raw) {
                    wl_event_loop_destroy(raw);
                }
            }

            EventLoop(const EventLoop&) = delete;
            EventLoop& operator=(const EventLoop&) = delete;

            void dispatch_pending(int rounds = 4) const {
                for (int i = 0; i < rounds; ++i) {
                    wl_event_loop_dispatch(raw, 5);
                }
            }
        };

        UniqueFd connect_socket(const std::filesystem::path& path) {
            sockaddr_un addr{};
            if (path.empty() || path.native().size() >= sizeof(addr.sun_path)) {
                return {};
            }
            UniqueFd fd(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0));
            if (!fd.valid()) {
                return {};
            }
            constexpr timeval timeout{.tv_sec = 2, .tv_usec = 0};
            setsockopt(fd.get(), SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
            setsockopt(fd.get(), SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
            addr.sun_family = AF_UNIX;
            std::memcpy(addr.sun_path, path.native().data(), path.native().size());
            if (connect(fd.get(), reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
                return {};
            }
            return fd;
        }

        void send_all(int fd, std::string_view data) {
            size_t off = 0;
            while (off < data.size()) {
                const ssize_t n = send(fd, data.data() + off, data.size() - off, MSG_NOSIGNAL);
                if (n < 0 && errno == EINTR) {
                    continue;
                }
                ASSERT_GT(n, 0);
                off += static_cast<size_t>(n);
            }
        }

        std::string recv_all(int fd) {
            std::string out;
            std::array<char, 4096> buf{};
            while (true) {
                const ssize_t n = recv(fd, buf.data(), buf.size(), 0);
                if (n < 0 && errno == EINTR) {
                    continue;
                }
                if (n <= 0) {
                    break;
                }
                out.append(buf.data(), static_cast<size_t>(n));
            }
            return out;
        }

        TEST(IpcProtocolTest, SocketNamesEnvelopesAndUniqueFd) {
            const std::string name = make_socket_name("wayland-1", 4242);
            EXPECT_EQ(name, "frost.wayland-1.4242.sock");
            EXPECT_TRUE(is_socket_name(name));
            EXPECT_FALSE(is_socket_name("frost.sock"));
            EXPECT_FALSE(is_socket_name("frost..sock"));
            EXPECT_FALSE(is_socket_name("other.wayland-1.sock"));
            EXPECT_FALSE(is_socket_name("frost.wayland-1.txt"));

            const json req = json::parse(make_request("outputs"));
            EXPECT_EQ(req[key_cmd], "outputs");

            const json ok = json::parse(make_ok(json{{"value", 7}}));
            EXPECT_TRUE(ok[key_ok].get<bool>());
            EXPECT_EQ(ok[key_data]["value"], 7);

            const json err = json::parse(make_error("boom"));
            EXPECT_FALSE(err[key_ok].get<bool>());
            EXPECT_EQ(err[key_error], "boom");

            int fds[2]{-1, -1};
            ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds), 0);
            UniqueFd a(fds[0]);
            UniqueFd b(fds[1]);
            EXPECT_TRUE(a.valid());
            UniqueFd moved = std::move(a);
            EXPECT_FALSE(a.valid()); // NOLINT(bugprone-use-after-move)
            EXPECT_TRUE(moved.valid());
            b = std::move(moved);
            EXPECT_FALSE(moved.valid()); // NOLINT(bugprone-use-after-move)
            EXPECT_TRUE(b.valid());
            b.reset(b.get());
            EXPECT_TRUE(b.valid());
            const int raw = b.release();
            EXPECT_FALSE(b.valid());
            EXPECT_EQ(close(raw), 0);
        }

        TEST(IpcServerTest, HandlesSyncRequestsCrLfEofAndOversizedPayload) {
            TempSocketDir dir;
            EventLoop loop;
            const auto path = dir.socket_path();

            Server server(loop.raw, path, [](Request&, std::string_view line) -> std::optional<std::string> {
                return make_ok(json{{"echo", line}});
            });
            ASSERT_TRUE(server.is_running());

            {
                UniqueFd client = connect_socket(path);
                ASSERT_TRUE(client.valid());
                send_all(client.get(), "hello\r\n");
                loop.dispatch_pending();
                const std::string reply = recv_all(client.get());
                ASSERT_FALSE(reply.empty());
                EXPECT_EQ(reply.back(), '\n');
                const json parsed = json::parse(reply);
                EXPECT_TRUE(parsed[key_ok].get<bool>());
                EXPECT_EQ(parsed[key_data]["echo"], "hello");
            }

            {
                UniqueFd client = connect_socket(path);
                ASSERT_TRUE(client.valid());
                send_all(client.get(), "eof-only");
                shutdown(client.get(), SHUT_WR);
                loop.dispatch_pending();
                const json parsed = json::parse(recv_all(client.get()));
                EXPECT_TRUE(parsed[key_ok].get<bool>());
                EXPECT_EQ(parsed[key_data]["echo"], "eof-only");
            }

            {
                UniqueFd client = connect_socket(path);
                ASSERT_TRUE(client.valid());
                std::string huge((size_t{64} * 1024) + 128, 'a');
                huge.push_back('\n');
                send_all(client.get(), huge);
                loop.dispatch_pending();
                const json parsed = json::parse(recv_all(client.get()));
                EXPECT_FALSE(parsed[key_ok].get<bool>());
                EXPECT_EQ(parsed[key_error], "request too large");
            }
        }

        TEST(IpcServerTest, HandlesAsyncReplyWithHalfClosedClient) {
            TempSocketDir dir;
            EventLoop loop;
            const auto path = dir.socket_path();

            AsyncReply pending;
            int disconnects = 0;

            Server server(loop.raw, path, [&](Request& req, std::string_view) -> std::optional<std::string> {
                pending = req.make_async_reply();
                req.set_async([&] { ++disconnects; });
                return std::nullopt;
            });
            ASSERT_TRUE(server.is_running());

            UniqueFd client = connect_socket(path);
            ASSERT_TRUE(client.valid());
            send_all(client.get(), make_request("pick-window") + "\n");
            shutdown(client.get(), SHUT_WR);
            loop.dispatch_pending();
            EXPECT_EQ(disconnects, 0);

            pending(make_ok(json{{"picked", 9}}));
            pending(make_ok(json{{"picked", 10}}));
            loop.dispatch_pending();

            const json parsed = json::parse(recv_all(client.get()));
            EXPECT_TRUE(parsed[key_ok].get<bool>());
            EXPECT_EQ(parsed[key_data]["picked"], 9);
            EXPECT_EQ(disconnects, 0);
        }

        TEST(IpcServerTest, HandlesImmediateAsyncReplyAndSyncReplyAfterSetAsync) {
            TempSocketDir dir;
            EventLoop loop;
            const auto path = dir.socket_path();

            int disconnects = 0;
            Server server(loop.raw, path, [&](Request& req, std::string_view line) -> std::optional<std::string> {
                const AsyncReply reply = req.make_async_reply();
                req.set_async([&] { ++disconnects; });
                if (line == "immediate") {
                    reply(make_ok(json{{"mode", "immediate"}}));
                    return std::nullopt;
                }
                return make_ok(json{{"mode", "sync-override"}});
            });
            ASSERT_TRUE(server.is_running());

            {
                UniqueFd client = connect_socket(path);
                ASSERT_TRUE(client.valid());
                send_all(client.get(), "immediate\n");
                loop.dispatch_pending();
                const json parsed = json::parse(recv_all(client.get()));
                EXPECT_TRUE(parsed[key_ok].get<bool>());
                EXPECT_EQ(parsed[key_data]["mode"], "immediate");
            }

            {
                UniqueFd client = connect_socket(path);
                ASSERT_TRUE(client.valid());
                send_all(client.get(), "override\n");
                loop.dispatch_pending();
                const json parsed = json::parse(recv_all(client.get()));
                EXPECT_TRUE(parsed[key_ok].get<bool>());
                EXPECT_EQ(parsed[key_data]["mode"], "sync-override");
            }

            EXPECT_EQ(disconnects, 0);
        }

        TEST(IpcServerTest, InvokesOnDisconnectWhenAsyncClientClosesOrServerDestroys) {
            TempSocketDir dir;
            EventLoop loop;
            const auto path = dir.socket_path();

            AsyncReply pending;
            int disconnects = 0;

            {
                Server server(loop.raw, path, [&](Request& req, std::string_view) -> std::optional<std::string> {
                    pending = req.make_async_reply();
                    req.set_async([&] {
                        ++disconnects;
                        pending(make_ok(json(nullptr)));
                    });
                    return std::nullopt;
                });
                ASSERT_TRUE(server.is_running());

                {
                    UniqueFd client = connect_socket(path);
                    ASSERT_TRUE(client.valid());
                    send_all(client.get(), "wait\n");
                    loop.dispatch_pending();
                    client.reset();
                    loop.dispatch_pending();
                    EXPECT_EQ(disconnects, 1);
                }

                UniqueFd client2 = connect_socket(path);
                ASSERT_TRUE(client2.valid());
                send_all(client2.get(), "wait2\n");
                loop.dispatch_pending();
                EXPECT_EQ(disconnects, 1);
            }

            EXPECT_EQ(disconnects, 2);
            EXPECT_FALSE(std::filesystem::exists(path));
        }

    }

}
