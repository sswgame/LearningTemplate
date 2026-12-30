/**
 * @file RHIRecordingBindings.h
 * @brief 기록 스트림 하나에 건 파이프라인 · 셰이더 슬롯 · 정점 스트림 · 루트 상수입니다. 공용 커맨드 컨텍스트(`IRHICommandContext`)가 들고, 백엔드는 드로우 · 디스패치 직전에 바뀐 것만 네이티브로 냅니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Graphics/RHI/Command/RHIGeometryBindings.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/RHI/RHISlotMask.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

#include <limits>

namespace sw
{
    /** @brief 루트 상수(푸시 상수)를 쓴 결과입니다. */
    ENUM()
    enum class RHIRootConstantWrite : uint8
    {
        Written,  ///< 썼다
        Empty,    ///< 쓸 값이 없다(개수 0 · 포인터 없음)
        Overflow, ///< 블록(`shaderslot::kRootConstantDwords`)을 넘는다 — 한 칸도 쓰지 않았다
    };

    /** @brief 셰이더 슬롯의 종류(레지스터 글자)입니다. 컴퓨트 셰이더 매개변수(`ComputeShaderParameter`)의 종류이기도 하다. */
    ENUM()
    enum class RHIShaderSlotType : uint8
    {
        ConstantBuffer,  ///< b#
        ShaderResource,  ///< t# — `RHIShaderSlots::kBufferResourceCount` 앞은 버퍼, 뒤는 텍스처(에뮬 백엔드의 머티리얼 · 엔진 칸)
        UnorderedAccess, ///< u#
        Count,
    };

    /**
     * @struct RHIShaderSlots
     * @brief 바인드 포인트(그래픽스 · 컴퓨트) 하나의 셰이더 슬롯 표입니다. 걸린 비트와 아직 내지 않은 비트를 종류마다 셉니다.
     * @details 바뀐 비트 가운데 걸린 칸은 걸고 걸리지 않은 칸은 뗀다 — 파이프라인이 바뀌어 비운 칸이 네이티브에 남지 않는다. 언리얼 RHI 의 state cache 와 같은 자리다.
     */
    struct SW_API RHIShaderSlots
    {
        static constexpr uint32 kConstantBufferCount  = shaderslot::kConstantBufferSlotCount;
        static constexpr uint32 kBufferResourceCount  = shaderslot::kSRVSlotCount;
        static constexpr uint32 kShaderResourceCount  = shaderslot::kEngineTexture0 + shaderslot::kEngineTextureCount;
        static constexpr uint32 kUnorderedAccessCount = shaderslot::kComputeUAVSlotCount;
        static constexpr uint32 kTypeCount            = static_cast<uint32>( RHIShaderSlotType::Count );
        static_assert( kBufferResourceCount <= shaderslot::kMaterialTexture0, "버퍼 슬롯 띠는 텍스처 슬롯 앞에서 끝난다" );

        /// @brief 종류 하나의 칸 비트입니다. 폭은 가장 넓은 t 를 따른다.
        using Mask = RHISlotMask<kShaderResourceCount>;

        RHIDescriptorIndex _arrIndex[kTypeCount][kShaderResourceCount];
        Mask               _arrBoundMask[kTypeCount]{}; ///< 걸린 칸
        Mask               _arrDirtyMask[kTypeCount]{}; ///< 마지막으로 낸 뒤 바뀐 칸(걸림 · 뗌 모두)

        RHIShaderSlots();

        /** @brief 칸에 번호를 겁니다(무효 번호는 뗀다). 같은 번호면 아무것도 바뀌지 않습니다. @p slot 은 종류의 슬롯 수보다 작아야 합니다. */
        void bind( RHIShaderSlotType type, uint32 slot, RHIDescriptorIndex index );
        /** @brief 걸린 칸을 모두 뗍니다(파이프라인이 바뀌었다). */
        void clear();
        /** @brief 네이티브 쪽 바인딩을 다른 것이 지웠습니다 — 걸린 칸을 모두 다시 냅니다. */
        void markAllDirty();
        /** @brief 걸린 칸 하나를 다시 냅니다(네이티브에서 그 칸만 뗐다). */
        void markDirty( RHIShaderSlotType type, uint32 slot );

        [[nodiscard]] bool isBound( RHIShaderSlotType type, uint32 slot ) const { return _arrBoundMask[static_cast<uint32>( type )].test( slot ); }
        [[nodiscard]] bool isDirty( RHIShaderSlotType type ) const { return _arrDirtyMask[static_cast<uint32>( type )].any(); }
        /** @brief 칸에 건 번호입니다. 걸리지 않았으면 무효 번호입니다. */
        [[nodiscard]] RHIDescriptorIndex get( RHIShaderSlotType type, uint32 slot ) const { return _arrIndex[static_cast<uint32>( type )][slot]; }

        /** @brief 종류를 가리지 않고 바뀐 칸이 있었는지 돌려주고 바뀐 비트를 모두 지웁니다. 칸마다 내지 않고 슬롯 전부로 그룹 하나를 짓는 백엔드(WebGPU)가 쓴다. */
        [[nodiscard]] bool consumeDirty()
        {
            Mask dirty{};
            for ( Mask& mask : _arrDirtyMask )
            {
                dirty |= mask;
                mask = Mask{};
            }
            return dirty.any();
        }
        /** @brief 바뀐 칸마다 @p visit( 칸 번호, 번호 )를 부르고 바뀐 비트를 지웁니다. 뗀 칸은 무효 번호로 옵니다. 템플릿이라 간접 호출이 없습니다. */
        template <typename VisitFn>
        void flush( RHIShaderSlotType type, VisitFn&& visit )
        {
            const Mask dirty                           = _arrDirtyMask[static_cast<uint32>( type )];
            _arrDirtyMask[static_cast<uint32>( type )] = Mask{};
            dirty.forEachSet( [this, type, &visit]( uint32 slot )
            { visit( slot, get( type, slot ) ); } );
        }
    };

    /** @brief 파이프라인을 거는 자리입니다. 그래픽스와 컴퓨트의 슬롯 · 루트 상수는 서로 독립입니다(D3D12 루트 인자와 같다). */
    ENUM()
    enum class RHIBindPoint : uint8
    {
        Graphics,
        Compute,
        Count,
    };

    /**
     * @struct RHIRecordingBindings
     * @brief 기록 스트림 하나의 바인딩 전부입니다(`IRHICommandContext` 의 멤버 — 규약을 지키는 코드가 한 벌이다).
     */
    struct SW_API RHIRecordingBindings
    {
        /**
         * @struct RootConstants
         * @brief 바인드 포인트 하나의 루트 상수 블록입니다. 바뀐 구간만 다음 드로우 · 디스패치가 냅니다.
         * @details 새 스트림의 값은 0 이고 모두 바뀐 것으로 시작한다 — 상수 버퍼로 흉내 내는 백엔드(DX11 · GL · WebGPU)가 앞 스트림의 값을 읽지 않는다.
         */
        struct SW_API RootConstants
        {
            static constexpr uint32 kMaskBitCount = std::numeric_limits<uint32>::digits;
            static_assert( shaderslot::kRootConstantDwords <= kMaskBitCount, "루트 상수 칸 비트가 uint32 에 들어가야 한다" );

            uint32 _arrDword[shaderslot::kRootConstantDwords]{};
            uint32 _dirtyBegin{ 0 };                             ///< 아직 내지 않은 첫 칸
            uint32 _dirtyEnd{ shaderslot::kRootConstantDwords }; ///< 아직 내지 않은 구간의 끝(시작과 같으면 낼 것이 없다)
            // 아래 셋은 개발 구성의 대조(`IRHICommandContext::validateRootConstants`)만 쓴다. 배포는 적지도 읽지도 않는다.
            uint32 _pendingMask{ 0 };    ///< 마지막 드로우 · 디스패치 뒤에 쓴 칸(다음 드로우 몫이다)
            uint32 _pipelineMask{ 0 };   ///< 지금 PSO 를 건 뒤로 드로우가 받은 칸
            uint32 _requiredDwords{ 0 }; ///< 지금 PSO 의 셰이더가 읽는 칸 수(`IRHIDevice::PipelineShaderInfo::_rootConstantBytes`, 모르면 0)

            /** @brief @p count 칸을 @p firstDword 부터 씁니다. 블록을 넘는 쓰기는 자르지 않고 통째로 거절합니다. */
            [[nodiscard]] RHIRootConstantWrite write( uint32 count, const void* pData, uint32 firstDword );

            /** @brief [@p firstDword, @p firstDword + @p count) 칸의 비트입니다. 구간은 블록 안이어야 합니다(`write` 가 거절하지 않은 구간). */
            [[nodiscard]] static constexpr uint32 makeDwordMask( uint32 count, uint32 firstDword ) { return ( count >= kMaskBitCount ? ~0u : ( ( 1u << count ) - 1u ) ) << firstDword; }
            /** @brief 새 PSO 를 걸었습니다. 그 셰이더는 @p requiredDwords 칸을 읽고, 아직 드로우가 받지 않은 쓰기는 이 PSO 몫이다. */
            void beginPipeline( uint32 requiredDwords )
            {
                _pipelineMask   = _pendingMask;
                _requiredDwords = requiredDwords;
            }
            /**
             * @brief 드로우 · 디스패치 하나가 쓰기를 받습니다. 셰이더가 읽는데 이 PSO 뒤로 쓰지 않은 칸, 또는 이번에 쓴 칸 가운데 셰이더 블록 밖의 칸을 돌려줍니다(없으면 0).
             * @details 블록 밖 쓰기는 셰이더가 블록을 가질 때만 본다 — 블록을 읽지 않아 컴파일러가 지운 셰이더(깊이 변형)도 C++ 는 같은 칸을 쓴다.
             */
            [[nodiscard]] uint32 consumeForDraw()
            {
                const uint32 requiredMask = makeDwordMask( _requiredDwords, 0 );
                const uint32 outsideMask  = _requiredDwords != 0 ? ( _pendingMask & ~requiredMask ) : 0u;
                _pipelineMask |= _pendingMask;
                _pendingMask = 0;
                return ( requiredMask & ~_pipelineMask ) | outsideMask;
            }
            [[nodiscard]] bool isDirty() const { return _dirtyBegin < _dirtyEnd; }
            void               markFlushed() { _dirtyBegin = _dirtyEnd = 0; }
            /** @brief 네이티브 쪽 값을 다른 것이 덮었습니다 — 다음 드로우 · 디스패치가 블록 전체를 다시 냅니다. */
            void markAllDirty()
            {
                _dirtyBegin = 0;
                _dirtyEnd   = shaderslot::kRootConstantDwords;
            }
        };

        static constexpr uint32 kBindPointCount = static_cast<uint32>( RHIBindPoint::Count );

        RHIGeometryBindings    _geometry;                          ///< 정점 슬롯과 인덱스 버퍼
        RHIShaderSlots         _arrSlots[kBindPointCount];         ///< 바인드 포인트마다의 셰이더 슬롯
        RootConstants          _arrRootConstants[kBindPointCount]; ///< 바인드 포인트마다의 루트 상수
        RHIPipelineStateHandle _graphicsPSO{ 0 };                  ///< 건 그래픽스 파이프라인(0 이면 없음)
        RHIPipelineStateHandle _computePSO{ 0 };                   ///< 건 컴퓨트 파이프라인(0 이면 없음)

        RHIShaderSlots&       getSlots( RHIBindPoint point ) { return _arrSlots[static_cast<uint32>( point )]; }
        const RHIShaderSlots& getSlots( RHIBindPoint point ) const { return _arrSlots[static_cast<uint32>( point )]; }
        RootConstants&        getRootConstants( RHIBindPoint point ) { return _arrRootConstants[static_cast<uint32>( point )]; }

        /** @brief 그래픽스 파이프라인을 겁니다. 다른 파이프라인이면 셰이더 슬롯과 정점 슬롯을 비우고, 같은 파이프라인이면 그대로 둡니다. */
        void setGraphicsPipeline( RHIPipelineStateHandle pso );
        /** @brief 컴퓨트 파이프라인을 겁니다. 다른 파이프라인이면 컴퓨트 슬롯을 비웁니다. */
        void setComputePipeline( RHIPipelineStateHandle pso );
        /** @brief 렌더 패스를 여는 것은 인코더를 새로 여는 것과 같다 — 그래픽스 파이프라인 · 슬롯 · 정점 · 인덱스를 비웁니다(WebGPU · Metal 인코더와 같다). 루트 상수는 남긴다. */
        void resetGraphics();
    };
} // namespace sw
