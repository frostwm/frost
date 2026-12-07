#pragma once

#include <cstdlib>
#include <optional>
#include <string>
#include <utility>

namespace frost::test {

    class ScopedEnv {
    public:
        ScopedEnv(std::string name, const char* value) : m_name(std::move(name)) {
            if (const char* prev = std::getenv(m_name.c_str())) {
                m_prev = prev;
            }
            if (value) {
                setenv(m_name.c_str(), value, 1);
            } else {
                unsetenv(m_name.c_str());
            }
        }

        ~ScopedEnv() {
            if (m_prev) {
                setenv(m_name.c_str(), m_prev->c_str(), 1);
            } else {
                unsetenv(m_name.c_str());
            }
        }

        ScopedEnv(const ScopedEnv&) = delete;
        ScopedEnv& operator=(const ScopedEnv&) = delete;
        ScopedEnv(ScopedEnv&&) = delete;
        ScopedEnv& operator=(ScopedEnv&&) = delete;

    private:
        std::string m_name;
        std::optional<std::string> m_prev;
    };

}
