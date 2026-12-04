#include <xanadu/core/buffer_store.hpp>
#include <xanadu/foundation/utf8.hpp>

namespace xanadu::core {

Result<std::shared_ptr<const std::string>, CoreError> BufferStore::register_immutable(
    const DocumentId& doc_id, std::string utf8_content) {
    if (!utf8::is_valid(utf8_content)) {
        return make_err(CoreError::InvalidUtf8);
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (auto it = buffers_.find(doc_id); it != buffers_.end()) {
        return it->second;
    }
    auto ptr = std::make_shared<const std::string>(std::move(utf8_content));
    buffers_.emplace(doc_id, ptr);
    return ptr;
}

std::shared_ptr<const std::string> BufferStore::find(const DocumentId& doc_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (auto it = buffers_.find(doc_id); it != buffers_.end()) {
        return it->second;
    }
    return nullptr;
}

bool BufferStore::contains(const DocumentId& doc_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return buffers_.contains(doc_id);
}

} // namespace xanadu::core
