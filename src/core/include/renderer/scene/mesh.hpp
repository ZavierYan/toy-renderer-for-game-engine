#pragma once

#include <renderer/asset/mesh_desc.hpp>
#include <renderer/frame/upload_manager.hpp>
#include <renderer/rhi/handle.hpp>
#include <renderer/rhi/rhi.hpp>
#include <renderer/rhi/types.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace renderer {

struct Submesh {
    uint32_t firstIndex = 0u;
    uint32_t indexCount = 0u;
    int32_t vertexOffset = 0;
    uint32_t materialSlot = 0u;
    rhi::PrimitiveTopology topology = rhi::PrimitiveTopology::TriangleList;
    asset::Aabb localBounds{};
};

// Pure geometric GPU asset holding vertex/index buffers, local AABB, and Submesh slices (ADR-0005).
class Mesh {
public:
    ~Mesh();

    Mesh(const Mesh&) = delete;
    Mesh& operator=(const Mesh&) = delete;

    [[nodiscard]] static std::shared_ptr<Mesh> CreateFromDesc(
        rhi::RhiDevice& device,
        frame::UploadManager& uploadManager,
        const asset::MeshDesc& desc);

    [[nodiscard]] std::string_view GetName() const noexcept { return name_; }
    [[nodiscard]] rhi::BufferHandle GetVertexBuffer() const noexcept { return vertexBuffer_; }
    [[nodiscard]] rhi::BufferHandle GetIndexBuffer() const noexcept { return indexBuffer_; }
    [[nodiscard]] uint32_t GetVertexCount() const noexcept { return vertexCount_; }
    [[nodiscard]] uint32_t GetIndexCount() const noexcept { return indexCount_; }
    [[nodiscard]] rhi::IndexType GetIndexType() const noexcept { return indexType_; }
    [[nodiscard]] const std::vector<Submesh>& GetSubmeshes() const noexcept { return submeshes_; }
    [[nodiscard]] const asset::Aabb& GetLocalBounds() const noexcept { return localBounds_; }
    [[nodiscard]] bool IsValid() const noexcept {
        return vertexBuffer_.IsValid() && indexBuffer_.IsValid() && !submeshes_.empty();
    }

    void SetBufferRetireCallback(std::function<void(rhi::BufferHandle)> callback);

private:
    explicit Mesh(rhi::RhiDevice& device) noexcept;

    rhi::RhiDevice& device_;
    std::string name_;
    rhi::BufferHandle vertexBuffer_{};
    rhi::BufferHandle indexBuffer_{};
    uint32_t vertexCount_ = 0u;
    uint32_t indexCount_ = 0u;
    rhi::IndexType indexType_ = rhi::IndexType::Uint32;
    std::vector<Submesh> submeshes_;
    asset::Aabb localBounds_{};
    std::function<void(rhi::BufferHandle)> retireBufferCallback_;
};

} // namespace renderer
