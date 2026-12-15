/**
 * @file lean_runtime.cpp
 * @brief Lean runtime start-up and the word format of the exported functions
 */
#include "lean_runtime.hpp"

#include <lean/lean.h>

#include <mutex>
#include <stdexcept>
#include <string>

// Module initialisers of MeshProto.Export.Abi, MeshProto.C2.Abi,
// MeshProto.LSP.Abi and MeshProto.LSC.Abi. Their names carry the Lake package
// name, so CMake passes them.
#ifndef LORAMESHER_LEAN_C1_MODULE_INIT
#error "LORAMESHER_LEAN_C1_MODULE_INIT must name the Lean module initialiser"
#endif
#ifndef LORAMESHER_LEAN_C2_MODULE_INIT
#error "LORAMESHER_LEAN_C2_MODULE_INIT must name the Lean module initialiser"
#endif
#ifndef LORAMESHER_LEAN_LSC_MODULE_INIT
#error "LORAMESHER_LEAN_LSC_MODULE_INIT must name the Lean module initialiser"
#endif
#ifndef LORAMESHER_LEAN_LSP_MODULE_INIT
#error "LORAMESHER_LEAN_LSP_MODULE_INIT must name the Lean module initialiser"
#endif

extern "C" {
lean_object* LORAMESHER_LEAN_C1_MODULE_INIT(uint8_t builtin);
lean_object* LORAMESHER_LEAN_C2_MODULE_INIT(uint8_t builtin);
lean_object* LORAMESHER_LEAN_LSP_MODULE_INIT(uint8_t builtin);
lean_object* LORAMESHER_LEAN_LSC_MODULE_INIT(uint8_t builtin);
// Runtime initialisation (not declared by lean.h)
void lean_initialize_runtime_module(void);
}

namespace loramesher {
namespace lean_proto {

namespace {

void CheckInitialisation(lean_object* result, const char* module) {
    if (!lean_io_result_is_ok(result)) {
        lean_io_result_show_error(result);
        lean_dec_ref(result);
        throw std::runtime_error(std::string("lean: initialisation of ") +
                                 module + " failed");
    }
    lean_dec_ref(result);
}

}  // namespace

void EnsureLeanInitialized() {
    static std::once_flag once;
    std::call_once(once, [] {
        lean_initialize_runtime_module();
        lean_set_panic_messages(false);
        lean_object* c1 = LORAMESHER_LEAN_C1_MODULE_INIT(1);
        lean_object* c2 = LORAMESHER_LEAN_C2_MODULE_INIT(1);
        lean_object* lsp = LORAMESHER_LEAN_LSP_MODULE_INIT(1);
        lean_object* lsc = LORAMESHER_LEAN_LSC_MODULE_INIT(1);
        lean_set_panic_messages(true);
        lean_io_mark_end_initialization();
        CheckInitialisation(c1, "MeshProto.Export.Abi");
        CheckInitialisation(c2, "MeshProto.C2.Abi");
        CheckInitialisation(lsp, "MeshProto.LSP.Abi");
        CheckInitialisation(lsc, "MeshProto.LSC.Abi");
    });
}

Bytes ToBytes(const Words& words) {
    Bytes bytes;
    bytes.reserve(words.size() * 8);
    for (uint64_t word : words) {
        for (int i = 0; i < 8; ++i) {
            bytes.push_back(static_cast<uint8_t>(word >> (8 * i)));
        }
    }
    return bytes;
}

std::optional<Words> ToWords(const Bytes& bytes) {
    if (bytes.size() % 8 != 0) {
        return std::nullopt;
    }
    Words words(bytes.size() / 8, 0);
    for (size_t i = 0; i < bytes.size(); ++i) {
        words[i / 8] |= uint64_t{bytes[i]} << (8 * (i % 8));
    }
    return words;
}

Words WordsOrThrow(const Bytes& bytes, const char* what) {
    std::optional<Words> words = ToWords(bytes);
    if (!words || words->empty()) {
        throw std::runtime_error(std::string("lean: ") + what +
                                 " returned no state");
    }
    return *words;
}

}  // namespace lean_proto
}  // namespace loramesher
