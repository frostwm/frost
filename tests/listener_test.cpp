#include "frost/listener.hpp"

#include <gtest/gtest.h>

namespace frost {

    namespace {

        TEST(ListenerTest, WlListenerAndListenerGroupDeliverAndUnlinkOnDestroy) {
            wl_signal sig{};
            wl_signal_init(&sig);

            int received = 0;
            {
                WlListener listener(&sig, [&](void* data) { received += *static_cast<int*>(data); });
                int val = 7;
                wl_signal_emit_mutable(&sig, &val);
                EXPECT_EQ(received, 7);
            }

            int val = 5;
            wl_signal_emit_mutable(&sig, &val);
            EXPECT_EQ(received, 7);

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
            payload = 99;
            wl_signal_emit_mutable(&sig, &payload);
            EXPECT_EQ(receiver.count, 1);
            EXPECT_EQ(receiver.last_value, 42);
        }

    }

}
