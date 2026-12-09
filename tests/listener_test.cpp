#include "frost/listener.hpp"

#include <gtest/gtest.h>

#include <memory>

namespace frost {

    namespace {

        TEST(ListenerTest, WlListenerDeliversAndUnlinksOnDestroy) {
            wl_signal sig{};
            wl_signal_init(&sig);

            int received = 0;
            {
                WlListener listener(&sig, [&](void* data) { received += *static_cast<int*>(data); });
                int val = 7;
                wl_signal_emit_mutable(&sig, &val);
                EXPECT_EQ(received, 7);
            }

            EXPECT_TRUE(wl_list_empty(&sig.listener_list));
            int val = 5;
            wl_signal_emit_mutable(&sig, &val);
            EXPECT_EQ(received, 7);
        }

        TEST(ListenerTest, ListenerGroupDeliversMemberCallbacksAndClears) {
            wl_signal sig{};
            wl_signal_init(&sig);

            struct Receiver {
                int count = 0;
                int last_value = 0;
                void on_ping() { ++count; }
                void on_value(const int* v) { last_value = *v; }
            };

            Receiver receiver;
            ListenerGroup group;
            group.listen(&sig, &receiver, &Receiver::on_ping);
            group.listen(&sig, &receiver, &Receiver::on_value);

            int payload = 42;
            wl_signal_emit_mutable(&sig, &payload);
            EXPECT_EQ(receiver.count, 1);
            EXPECT_EQ(receiver.last_value, 42);

            group.clear();
            EXPECT_TRUE(wl_list_empty(&sig.listener_list));
            payload = 99;
            wl_signal_emit_mutable(&sig, &payload);
            EXPECT_EQ(receiver.count, 1);
            EXPECT_EQ(receiver.last_value, 42);
        }

        TEST(ListenerTest, WlListenerRebindsResetsAndSupportsSelfDestroyingConnectOnce) {
            wl_signal sig_a{};
            wl_signal sig_b{};
            wl_signal_init(&sig_a);
            wl_signal_init(&sig_b);

            int hits_a = 0;
            int hits_b = 0;
            {
                WlListener listener;
                EXPECT_FALSE(listener.is_connected());

                listener.connect(&sig_a, nullptr);
                EXPECT_FALSE(listener.is_connected());
                EXPECT_TRUE(wl_list_empty(&sig_a.listener_list));

                listener.connect(&sig_a, [&](void*) { ++hits_a; });
                EXPECT_TRUE(listener.is_connected());
                wl_signal_emit_mutable(&sig_a, nullptr);
                EXPECT_EQ(hits_a, 1);

                listener.connect(&sig_b, [&](void*) { ++hits_b; });
                EXPECT_TRUE(wl_list_empty(&sig_a.listener_list));
                wl_signal_emit_mutable(&sig_a, nullptr);
                wl_signal_emit_mutable(&sig_b, nullptr);
                EXPECT_EQ(hits_a, 1);
                EXPECT_EQ(hits_b, 1);

                listener.reset();
                EXPECT_FALSE(listener.is_connected());
                EXPECT_TRUE(wl_list_empty(&sig_b.listener_list));

                struct Receiver {
                    int pings = 0;
                    int value = 0;
                    void on_ping() { ++pings; }
                    void on_value(const int* v) { value = *v; }
                };
                Receiver receiver;
                listener.connect(&sig_a, &receiver, &Receiver::on_ping);
                wl_signal_emit_mutable(&sig_a, nullptr);
                EXPECT_EQ(receiver.pings, 1);

                listener.connect(&sig_b, &receiver, &Receiver::on_value);
                int payload = 19;
                wl_signal_emit_mutable(&sig_b, &payload);
                EXPECT_EQ(receiver.value, 19);

                listener.connect_once(&sig_a, &receiver, &Receiver::on_ping);
                wl_signal_emit_mutable(&sig_a, nullptr);
                wl_signal_emit_mutable(&sig_a, nullptr);
                EXPECT_EQ(receiver.pings, 2);
                EXPECT_FALSE(listener.is_connected());

                listener.connect_once(&sig_a, [&](void*) {
                    ++hits_a;
                    listener.connect(&sig_b, [&](void*) { ++hits_b; });
                });
                wl_signal_emit_mutable(&sig_a, nullptr);
                EXPECT_EQ(hits_a, 2);
                EXPECT_TRUE(listener.is_connected());
                wl_signal_emit_mutable(&sig_b, nullptr);
                EXPECT_EQ(hits_b, 2);
            }
            EXPECT_TRUE(wl_list_empty(&sig_a.listener_list));
            EXPECT_TRUE(wl_list_empty(&sig_b.listener_list));

            struct SelfDestroying {
                WlListener listener;
                int* count = nullptr;
            };
            int once_hits = 0;
            auto holder = std::make_unique<SelfDestroying>();
            holder->count = &once_hits;
            holder->listener.connect_once(&sig_a, [&holder](void*) {
                ++(*holder->count);
                holder.reset();
            });
            wl_signal_emit_mutable(&sig_a, nullptr);
            EXPECT_EQ(once_hits, 1);
            EXPECT_EQ(holder, nullptr);
            EXPECT_TRUE(wl_list_empty(&sig_a.listener_list));
        }

    }

}
