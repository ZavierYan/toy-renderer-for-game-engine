#include <renderer/scene/mesh.hpp>

#include <cstring>

namespace renderer {

Mesh::Mesh(rhi::RhiDevice& device) noexcept : device_(device) {}

Mesh::~Mesh() {
    auto releaseBuf = [&](rhi::BufferHandle& handle) {
        if (!handle.IsValid()) {
            return;
        }
        if (retireBufferCallback_) {
            retireBufferCallback_(handle);
        } else {
            device_.DestroyBuffer(handle);
        }
        handle = {};
    };
    releaseBuf(vertexBuffer_);
    releaseBuf(indexBuffer_);
}

void Mesh::SetBufferRetireCallback(std::function<void(rhi::BufferHandle)> callback) {
    retireBufferCallback_ = std::move(callback);
}

std::shared_ptr<Mesh> Mesh::CreateFromDesc(
    rhi::RhiDevice& device,
    frame::UploadManager& uploadManager,
    const asset::MeshDesc& desc) {
    if (desc.vertices.empty() || desc.GetIndexCount() == 0u || desc.submeshes.empty()) {
        return nullptr;
    }

    auto mesh = std::shared_ptr<Mesh>(new Mesh(device));
    mesh->name_ = desc.name.empty() ? "Mesh" : desc.name;
    mesh->vertexCount_ = static_cast<uint32_t>(desc.vertices.size());
    mesh->indexType_ = desc.indexType;
    mesh->indexCount_ = static_cast<uint32_t>(desc.GetIndexCount());
    mesh->localBounds_ = desc.localBounds;

    const uint64_t vertexBytes = static_cast<uint64_t>(desc.vertices.size()) * sizeof(asset::Vertex);
    const std::string vbName = mesh->name_ + "_VB";
    rhi::BufferDesc vbDesc{};
    vbDesc.size = vertexBytes;
    vbDesc.usage = rhi::BufferUsageFlags::Vertex | rhi::BufferUsageFlags::TransferDst;
    vbDesc.memoryUsage = rhi::MemoryUsage::GpuOnly;
    vbDesc.debugName = vbName;
    mesh->vertexBuffer_ = device.CreateBuffer(vbDesc);
    if (!mesh->vertexBuffer_.IsValid()) {
        return nullptr;
    }

    const uint64_t indexStride = (desc.indexType == rhi::IndexType::Uint16) ? sizeof(uint16_t) : sizeof(uint32_t);
    const uint64_t indexBytes = static_cast<uint64_t>(mesh->indexCount_) * indexStride;
    const void* indexData = (desc.indexType == rhi::IndexType::Uint16)
        ? static_cast<const void*>(desc.indices16.data())
        : static_cast<const void*>(desc.indices32.data());

    const std::string ibName = mesh->name_ + "_IB";
    rhi::BufferDesc ibDesc{};
    ibDesc.size = indexBytes;
    ibDesc.usage = rhi::BufferUsageFlags::Index | rhi::BufferUsageFlags::TransferDst;
    ibDesc.memoryUsage = rhi::MemoryUsage::GpuOnly;
    ibDesc.debugName = ibName;
    mesh->indexBuffer_ = device.CreateBuffer(ibDesc);
    if (!mesh->indexBuffer_.IsValid()) {
        return nullptr;
    }

    const uint64_t vbTicket = uploadManager.EnqueueBufferUpload(
        mesh->vertexBuffer_,
        0u,
        desc.vertices.data(),
        vertexBytes,
        rhi::ResourceState::VertexBuffer);
    const uint64_t ibTicket = uploadManager.EnqueueBufferUpload(
        mesh->indexBuffer_,
        0u,
        indexData,
        indexBytes,
        rhi::ResourceState::IndexBuffer);
    if (vbTicket == 0u || ibTicket == 0u) {
        return nullptr;
    }

    mesh->submeshes_.reserve(desc.submeshes.size());
    for (const auto& sm : desc.submeshes) {
        mesh->submeshes_.push_back(Submesh{
            .firstIndex = sm.firstIndex,
            .indexCount = sm.indexCount,
            .vertexOffset = sm.vertexOffset,
            .materialSlot = sm.materialSlot,
            .topology = sm.topology,
            .localBounds = sm.localBounds,
        });
    }

    return mesh;
}

} // namespace renderer
