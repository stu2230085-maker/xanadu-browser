#pragma once

#include <xanadu/foundation/result.hpp>
#include <xanadu/core/span.hpp>

#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace xanadu::core {

// Shared registry of immutable UTF-8 origin content buffers (I-space).
// Enables O(1) zero-copy transclusion across any number of XanaduDocuments.
class BufferStore {
public:
    // Registers (or returns existing) immutable UTF-8 buffer under doc_id.
    // Input is validated to be valid UTF-8; invalid input returns CoreError::InvalidUtf8.
    Result<std::shared_ptr<const std::string>, CoreError> register_immutable(
        const DocumentId& doc_id, std::string utf8_content);

    [[nodiscard]] std::shared_ptr<const std::string> find(const DocumentId& doc_id) const;
    [[nodiscard]] bool contains(const DocumentId& doc_id) const;

private:
    mutable std::mutex mutex_;
    std::unordered_map<DocumentId, std::shared_ptr<const std::string>> buffers_;
};

} // namespace xanadu::core
