/**
 * @file json_writer.hpp
 * @brief Minimal JSON object writer of the scenario programs
 */
#pragma once

#include <cstdio>
#include <ostream>
#include <string>

namespace loramesher {
namespace lean_proto {

/// Writes one JSON object member per call, comma separated
class JsonObject {
   public:
    explicit JsonObject(std::ostream& out) : out_(out) { out_ << '{'; }

    ~JsonObject() { out_ << '}'; }

    template <typename T>
    JsonObject& Add(const std::string& key, const T& value) {
        Key(key);
        out_ << value;
        return *this;
    }

    JsonObject& Add(const std::string& key, double value) {
        Key(key);
        char text[64];
        std::snprintf(text, sizeof(text), "%.9g", value);
        out_ << text;
        return *this;
    }

    JsonObject& Add(const std::string& key, bool value) {
        Key(key);
        out_ << (value ? "true" : "false");
        return *this;
    }

    JsonObject& Add(const std::string& key, const std::string& value) {
        Key(key);
        out_ << '"' << value << '"';
        return *this;
    }

    JsonObject& Add(const std::string& key, const char* value) {
        return Add(key, std::string(value));
    }

    /// Starts a member whose value the caller writes
    std::ostream& Key(const std::string& key) {
        if (!first_) {
            out_ << ", ";
        }
        first_ = false;
        out_ << '"' << key << "\": ";
        return out_;
    }

   private:
    std::ostream& out_;
    bool first_ = true;
};

}  // namespace lean_proto
}  // namespace loramesher
