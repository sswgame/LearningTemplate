/**
 * @file RHIBufferDesc.h
 * @brief 범용 버퍼 서술체와 버퍼 부분 갱신 조각입니다.
 */
#pragma once
#include "Core/Base/EnumUtil.h"

#include "Engine/GraphicsCore/RHIFormat.h"

#include <initializer_list>

namespace sw
{
    // 플래그 연산자(`|`)는 생성된 `FlagOps.gen.h` 가 열어 리플렉션 파서가 이 헤더를 읽을 때는 없다. `EnumUtil::setFlag` 로 묶는다.
    /** @brief 셰이더가 읽기만 하는 구조 버퍼의 용도입니다. */
    inline constexpr RHIBufferUsage kRHIStructuredReadUsage = EnumUtil::setFlag( RHIBufferUsage::Structured, RHIBufferUsage::ShaderResource );
    /** @brief 컴퓨트가 쓰고 셰이더가 읽는 구조 버퍼의 용도입니다. */
    inline constexpr RHIBufferUsage kRHIStructuredReadWriteUsage = EnumUtil::setFlag( kRHIStructuredReadUsage, RHIBufferUsage::UnorderedAccess );

    /**
     * @brief 버퍼의 종류입니다. `IRHIDevice::createBuffer` 가 서술(`RHIBufferDesc::_kind`)로 받아 백엔드 생성을 고르고 만들 때 적는다(`IRHIDevice::trackCreated`).
     *        복사 · 간접 인자 · 되읽기 입구는 백엔드를 묻지 않고 적힌 값으로 거절한다.
     * @details 받는 종류는 다섯 백엔드의 생성 용도가 모두 허락하는 것만이다. 상수 · 인덱스 · 읽기 버퍼는 Vulkan TRANSFER_SRC · WebGPU CopySrc 가 없어 복사 원본이 될 수 없다.
     *          정점 버퍼(`Vertex`, 내용을 담아 만든 정적 버퍼) · 상수 · 인덱스 버퍼는 복사 도착으로 받지 않는다(복사로 채우는 버퍼는 `GPUVertex`). 간접 인자 용도(Vulkan INDIRECT_BUFFER · WebGPU Indirect)는 구조 버퍼에만 있다.
     */
    enum class RHIBufferKind : uint8
    {
        Constant,     ///< 통째로 묶는 상수 버퍼(`_sizeBytes`)
        Structured,   ///< 구조 · 원시 · 간접 인자 버퍼(`_elementSize` · `_elementCount` · `_sizeBytes` · `_usage`, 처음 내용은 골라서)
        Vertex,       ///< 내용을 담아 만드는 정점 버퍼(`_pInitialData` · `_sizeBytes`)
        GPUVertex,    ///< 복사로 채우는 정점 버퍼(`_sizeBytes`)
        Index,        ///< 내용을 담아 만드는 인덱스 버퍼(`_pInitialData` · `_sizeBytes`)
        Readback,     ///< 되읽기 버퍼(`_elementSize` · `_elementCount`). 입구가 곱을 검사해 `_sizeBytes` 를 채운 뒤 백엔드에 넘긴다
        ConstantPage, ///< 구간으로 나눠 쓰는 상수 버퍼 페이지(`_sizeBytes`). 만든 뒤에는 `Constant` 로 적는다(구간 · 갱신 규칙이 같다)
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
        uint32 _sourceOffset{ 0 };      ///< 넘긴 원본 포인터 기준 바이트 오프셋
        uint32 _destinationOffset{ 0 }; ///< 목적 버퍼 안의 바이트 오프셋
        uint32 _sizeBytes{ 0 };         ///< 옮길 바이트 수
    };

    /**
     * @struct RHIBufferDesc
     * @brief 버퍼를 만들 때 쓰는 서술체입니다. 모든 종류가 이 하나로 `IRHIDevice::createBuffer` 에 들어간다(언리얼 `RHICreateBuffer( FRHIBufferCreateDesc )` 자리).
     * @details 종류(`_kind`)마다 읽는 칸이 다르다(`RHIBufferKind` 의 각 값 설명).
     */
    struct RHIBufferDesc
    {
        uint32         _sizeBytes{ 0 };
        uint32         _elementSize{ 0 }; ///< 구조 버퍼의 stride 입니다. raw 버퍼와 바이트 버퍼는 0 입니다.
        uint32         _elementCount{ 0 };
        RHIBufferUsage _usage        = RHIBufferUsage::None;
        RHIBufferKind  _kind         = RHIBufferKind::Structured;
        const void*    _pInitialData = nullptr;
    };
} // namespace sw
