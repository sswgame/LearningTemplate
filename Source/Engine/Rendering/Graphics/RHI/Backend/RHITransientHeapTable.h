/**
 * @file RHITransientHeapTable.h
 * @brief 트랜지언트 힙(`IRHIDevice::createTransientHeap`) 핸들 표입니다. 힙을 직접 만드는 백엔드(DX12 · Vulkan)가 같은 차례로 발급 · 조회 · 지우기를 한다.
 */
#pragma once
#include "Core/Container/IDAllocator.h"
#include "Core/Container/unordered_map.h"

#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"

namespace sw
{
    /**
     * @class RHITransientHeapTable
     * @brief 힙 핸들 → 백엔드 힙(@p THeap — DX12 `ComPtr<D3D12MA::Allocation>`, Vulkan `shared_ptr<VulkanHeapMemory>`) 표입니다. 잠그지 않는다 — 생성 · 파괴는 셋업 스레드다.
     * @details 표에서 지워도 그 위의 placed 텍스처가 각자 힙 참조를 들어, 마지막 텍스처가 (해제 큐가 GPU 를 기다린 뒤) 놓일 때 힙이 사라진다. 핸들 값은 다시 쓰지 않는다.
     */
    template <typename THeap>
    class RHITransientHeapTable
    {
    public:
        /** @brief 힙을 표에 넣고 새 핸들을 돌려줍니다. */
        RHITransientHeapHandle add( THeap heap )
        {
            const RHITransientHeapHandle handle{ _idAllocator.allocate() };
            _mapHeap.emplace( handle, std::move( heap ) );
            return handle;
        }
        /** @brief @p heap 의 힙입니다. 없으면 nullptr 입니다. */
        const THeap* find( RHITransientHeapHandle heap ) const
        {
            const auto it = _mapHeap.find( heap );
            return it != _mapHeap.end() ? std::addressof( it->second ) : nullptr; // ComPtr 은 단항 & 를 덮어 COM 출력 칸을 준다
        }
        /** @brief @p heap 을 표에서 지웁니다. 있었으면 true 입니다. */
        bool erase( RHITransientHeapHandle heap ) { return _mapHeap.erase( heap ) != 0; }
        /** @brief 표를 비웁니다(장치 종료 — 텍스처 표보다 먼저 비워 마지막 참조가 장치가 살아 있을 때 놓이게 한다). */
        void clear() { _mapHeap.clear(); }

    private:
        unordered_map<RHITransientHeapHandle, THeap> _mapHeap;
        IDAllocator<uint64>                          _idAllocator; ///< 힙 핸들의 packed 값
    };
} // namespace sw
