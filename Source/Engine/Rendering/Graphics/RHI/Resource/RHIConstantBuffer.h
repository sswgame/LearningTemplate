/**
 * @file RHIConstantBuffer.h
 * @brief 상수 버퍼 하나와 그 bindless 인덱스를 함께 보관합니다. `RHIStructuredBuffer` 의 형제입니다.
 * @details 렌더러가 만드는 상수 버퍼는 언제나 같은 흐름을 거칩니다: **만들고 → bindless 에 등록하고 → 쓸 때 갱신하고 →
 *          등록 해제한 뒤 지웁니다.** 이 네 단계가 타입 없이 흩어져 있으면 두 가지가 생깁니다.
 *          (1) `{RHIBufferHandle, RHIDescriptorIndex}` 멤버 쌍이 클래스마다 따로 자랍니다(컴퓨트 디스패치 네 곳이 그랬습니다),
 *          (2) 해제 순서를 아는 코드가 부르는 쪽마다 복사됩니다. 실제로 `FrameRenderer` 는 그 순서를 아는 람다를
 *          함수 안에 두고 다섯 번 불렀습니다.
 *
 *          인덱스를 먼저 등록 해제하고 버퍼를 지우는 순서가 중요합니다. 반대로 하면 bindless 레지스트리에
 *          죽은 핸들을 가리키는 항목이 남습니다(`RHIStructuredBuffer` 과 같은 이유).
 *
 * @note 구조버퍼가 아니라 상수버퍼입니다. 용량이 프레임마다 변하지 않으므로 `ensureCapacity` 가 아니라 `create` 입니다.
 *       메시 버퍼(`MeshRenderData`)는 이 타입이 아니라 `MeshRenderData::DeviceBuffer` 를 씁니다: 그쪽은 "어느 디바이스의
 *       것인가" 를 함께 알아야 하고(디바이스 수명 통보를 받습니다) 여기는 소유자가 해제 시점을 이미 압니다.
 */
#pragma once
#include "Core/Base/Macros.h"

#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"

namespace sw
{
    class IRHICommandList;
    class IRHIPassCommandList;
    class IRHIDevice;

    /**
     * @struct RHIConstantBuffer
     * @brief 상수 버퍼와 bindless 인덱스입니다. 생성, 갱신, 해제를 한 곳에 모읍니다. 옮기기만 됩니다(사본이 있으면 같은 버퍼를 두 번 놓는다).
     */
    struct SW_API RHIConstantBuffer
    {
        RHIBufferHandle   _buffer{ 0 };
        RHIBufferSRVIndex _index{ kInvalidDescriptorIndex };

        RHIConstantBuffer() = default;
        RHIConstantBuffer( RHIConstantBuffer&& other ) noexcept { swap( other ); }
        RHIConstantBuffer& operator=( RHIConstantBuffer&& other ) noexcept
        {
            swap( other );
            return *this;
        }
        RHIConstantBuffer( const RHIConstantBuffer& )            = delete;
        RHIConstantBuffer& operator=( const RHIConstantBuffer& ) = delete;

        /** @brief 두 칸의 내용을 맞바꿉니다. 옮기기가 쓴다 — 대입한 쪽의 옛 내용은 @p other 에 남는다(임시면 잊는다). */
        void swap( RHIConstantBuffer& other ) noexcept
        {
            std::swap( _buffer, other._buffer );
            std::swap( _index, other._index );
        }
        /** @brief 버퍼와 인덱스가 둘 다 살아 있어 바인딩해도 되는 상태인지 확인합니다. */
        bool isValid() const { return _buffer != nullptr && _index != kInvalidDescriptorIndex; }

        /**
         * @brief 상수버퍼를 만들고 bindless 에 등록합니다. 이미 있으면 그대로 둡니다.
         * @details 버퍼는 만들어졌는데 등록이 실패하면 버퍼도 놓아 둘 다 비운 채 false 입니다. 빈 상태를 `isValid()` 가
         *          거릅니다(그리기는 살고 그 디스패치만 꺼집니다).
         * @return 바인딩할 수 있는 상태면 true 입니다.
         */
        [[nodiscard]] bool create( IRHIDevice* pDevice, uint32 byteSize );

        /** @brief 기록 중에 내용을 갱신합니다. `cmd` 의 디스패치와 드로우가 이 값을 봅니다(버퍼가 없으면 아무것도 하지 않습니다). */
        void update( IRHIPassCommandList& cmd, const void* pData, uint32 byteSize ) const;

        /** @brief 인덱스를 등록 해제하고 버퍼를 지웁니다. 여러 번 불러도 안전합니다. */
        void release( IRHIDevice* pDevice );

    private:
        /** @brief 디바이스가 이미 사라졌을 때 값만 잊습니다(destroy 를 부르면 해제 후 사용입니다). */
        void clear() { *this = RHIConstantBuffer{}; }
    };
} // namespace sw
