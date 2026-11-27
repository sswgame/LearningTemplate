/**
 * @file RHIBufferDesc.h
 * @brief 범용 버퍼 서술체와 버퍼 부분 갱신 조각입니다.
 */
#pragma once
#include "Core/Foundation/EnumUtil.h"

#include "Engine/Graphics/RHI/RHIFormat.h"

#include <initializer_list>

namespace sw
{
    /**
     * @brief 버퍼를 만든 공용 생성 입구입니다. 입구가 만들 때 적고(`IRHIResourceFactory::trackCreated`), 복사 · 간접 인자 · 되읽기 입구가 백엔드를 묻지 않고 이 값으로 거절한다.
     * @details 받는 종류는 다섯 백엔드의 생성 용도가 모두 허락하는 것만이다. 상수 · 인덱스 · 읽기 버퍼는 Vulkan TRANSFER_SRC · WebGPU CopySrc 가 없어 복사 원본이 될 수 없다.
     *          정점 버퍼(`createVertexBuffer`, 내용을 담아 만든 정적 버퍼) · 상수 · 인덱스 버퍼는 복사 도착으로 받지 않는다(복사로 채우는 버퍼는 `createGPUVertexBuffer`). 간접 인자 용도(Vulkan INDIRECT_BUFFER · WebGPU Indirect)는 구조 버퍼에만 있다.
     */
    enum class RHIBufferKind : uint8
    {
        Constant,   ///< `createConstantBuffer` · `createConstantBufferPage`
        Structured, ///< `createStructuredBuffer` · `createBuffer`
        Vertex,     ///< `createVertexBuffer`(내용을 담아 만든다)
        GPUVertex,  ///< `createGPUVertexBuffer`(복사로 채운다)
        Index,      ///< `createIndexBuffer`
        Readback,   ///< `createReadbackBuffer`
    };

    /** @brief 입구가 받는 버퍼 종류의 모음입니다. */
    class RHIBufferKindSet
    {
    public:
        constexpr RHIBufferKindSet( std::initializer_list<RHIBufferKind> listKind )
            : _bits{ 0 }
        {
            for ( const RHIBufferKind kind : listKind )
            {
                _bits = static_cast<uint8>( _bits | toBit( kind ) );
            }
        }

        [[nodiscard]] constexpr bool contains( RHIBufferKind kind ) const { return ( _bits & toBit( kind ) ) != 0; }

    private:
        static constexpr uint8 toBit( RHIBufferKind kind ) { return EnumUtil::bit<uint8>( kind ); }

    private:
        uint8 _bits;
    };

    /**
     * @struct RHIBufferCopyRegion
     * @brief 버퍼 부분 갱신의 한 조각입니다. 원본 블롭 안의 위치, 목적 버퍼 안의 위치, 크기를 가집니다.
     * @details 여러 조각을 한 번의 호출로 넘기려고 만든 구조체다. 조각마다 따로 부르면 백엔드가
     *          스테이징 확보와 큐 제출을 그만큼 반복한다(DX12 에서 호출당 약 3.3µs).
     */
    struct RHIBufferCopyRegion
    {
        uint32 _srcOffset{ 0 }; ///< 넘긴 원본 포인터 기준 바이트 오프셋
        uint32 _dstOffset{ 0 }; ///< 목적 버퍼 안의 바이트 오프셋
        uint32 _sizeBytes{ 0 }; ///< 옮길 바이트 수
    };

    /**
     * @struct RHIBufferDesc
     * @brief 범용 버퍼를 만들 때 쓰는 서술체입니다.
     */
    struct RHIBufferDesc
    {
        uint32         _sizeBytes{ 0 };
        uint32         _elementSize{ 0 }; ///< 구조 버퍼의 stride 입니다. raw 버퍼와 바이트 버퍼는 0 입니다.
        uint32         _elementCount{ 0 };
        RHIBufferUsage _usage        = RHIBufferUsage::None;
        const void*    _pInitialData = nullptr;
    };
} // namespace sw
