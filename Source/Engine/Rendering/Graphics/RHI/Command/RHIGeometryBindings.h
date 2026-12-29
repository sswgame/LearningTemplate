/**
 * @file RHIGeometryBindings.h
 * @brief 커맨드 컨텍스트가 건 지오메트리 버퍼(정점 슬롯들과 인덱스 버퍼)와 PSO 의 정점 레이아웃입니다. 다섯 백엔드가 같은 칸 · 같은 규칙으로 들고 드로우 때 겁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIDrawDiagnostics.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIVertexAttributeFormat.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"

namespace sw
{
    /**
     * @struct RHIVertexLayout
     * @brief PSO 의 정점 레이아웃 — 셰이더가 읽는 정점 버퍼 슬롯(`RHIShaderRequest::toVertexSlotMask`)과 입력 레이아웃을 지은 메시 정점 형식입니다.
     * @details 다섯 백엔드의 PSO 기록이 하나씩 들고 드로우 때 `RHIGeometryBindings::bindVertexBuffersForDraw` 에 넘긴다. 정점 입력이 없는 셰이더는 슬롯이 비어 아무것도 걸지 않는다
     *          (언리얼의 빈 정점 선언 · Godot 의 빈 정점 포맷).
     */
    struct RHIVertexLayout
    {
        uint32           _slotMask{ 0 };
        MeshVertexFormat _format{ MeshVertexFormat::Packed };
    };

    /**
     * @brief 버퍼 하나를 건 칸입니다 — 버퍼 · 원소 크기(정점 하나, 인덱스는 2 또는 4) · 시작 바이트. 버퍼 0 은 비어 있다는 뜻입니다.
     * @details `_bufferBytes` 는 드로우의 범위 검사가 처음 물어 채우는 버퍼 크기입니다(0 = 아직 안 물음). 핸들 하나의 크기는 바뀌지 않고, 걸기 · 비우기는 칸을 통째로 다시 쓴다.
     */
    struct RHIBufferBinding
    {
        RHIBufferHandle _buffer{ 0 };
        uint32          _stride{ 0 };
        uint32          _offset{ 0 };
        mutable uint64  _bufferBytes{ 0 }; ///< 상수 문맥의 범위 검사가 채우는 캐시

        /** @brief 인덱스 칸의 원소가 16 비트면 true, 32 비트면 false 입니다. 백엔드가 네이티브 인덱스 형식을 고를 때 씁니다. */
        bool isIndex16Bit() const { return _stride == sizeof( uint16 ); }
    };

    /**
     * @struct RHINativeGeometryShadow
     * @brief 네이티브 입력 어셈블러(정점 슬롯 · 인덱스)에 마지막으로 건 버퍼의 그림자입니다 — 같은 버퍼를 다시 거는 `IASet*` 를 드로우마다 내지 않기 위한 것입니다(언리얼 D3D12 `FD3D12StateCache` 의 스트림 소스 비교 자리).
     * @details 버퍼 · 원소 크기 · 시작 바이트에 더해 풀어낸 네이티브 자원 주소까지 같아야 같다고 본다(핸들은 세대가 있어 지워진 버퍼가 다시 같을 수 없고, 주소는 링으로 풀리는 버퍼가 프레임 칸마다 다른 자원을 가리킬 때를 잡는다).
     *          기록 스트림의 네이티브 상태가 지워지는 자리(DX12 는 리스트 Reset, DX11 은 `D3D11RHICommandContext::invalidateNativeShadow`)에서 `invalidate` 해야 한다 — 빈 칸은 "모름" 이라 늘 건다. 부서진 버퍼 판정은 풀어내는 쪽이 매 드로우 하므로 그림자가 가리지 않는다.
     */
    struct RHINativeGeometryShadow
    {
        struct Entry
        {
            RHIBufferBinding _binding;
            const void*      _pNative{ nullptr };
        };
        Entry _arrVertexSlot[constant::render::kVertexBufferSlotCount];
        Entry _index;

        /** @brief 모든 칸을 "모름" 으로 둡니다. */
        void invalidate() { *this = RHINativeGeometryShadow{}; }
        /** @brief 정점 슬롯 @p slot 의 그림자를 @p binding · @p pNative 로 맞추고, 네이티브에 새로 걸어야 하면 true 를 돌려줍니다. */
        [[nodiscard]] bool updateVertexSlot( uint32 slot, const RHIBufferBinding& binding, const void* pNative ) { return update( _arrVertexSlot[slot], binding, pNative ); }
        /** @brief 인덱스 버퍼의 그림자를 맞추고, 네이티브에 새로 걸어야 하면 true 를 돌려줍니다. */
        [[nodiscard]] bool updateIndexBuffer( const RHIBufferBinding& binding, const void* pNative ) { return update( _index, binding, pNative ); }

    private:
        static bool update( Entry& entry, const RHIBufferBinding& binding, const void* pNative )
        {
            const bool bSame = entry._pNative == pNative && entry._binding._buffer == binding._buffer && entry._binding._stride == binding._stride && entry._binding._offset == binding._offset;
            if ( bSame )
                return false;
            entry._binding = binding;
            entry._pNative = pNative;
            return true;
        }
    };

    /**
     * @struct RHIGeometryBindings
     * @brief `setVertexBuffer` · `setIndexBuffer` 로 건 정점 슬롯들(`constant::render::kVertexBufferSlotCount` 칸)과 인덱스 버퍼입니다.
     * @details 드로우 때 건다 — PSO 가 읽는 정점 슬롯이 비었거나 원소 크기가 형식과 다르거나, 건 버퍼가 부서졌거나, 인덱스 드로우에 인덱스 버퍼가 없으면 알리고 그 드로우를
     *          버린다(직전 드로우의 버퍼로 그리지 않는다). 판정과 알림은 여기 하나고, 백엔드는 버퍼 하나를 실제로 거는 일만 넘긴다. 예전에는 백엔드마다 칸과 규칙이 달라
     *          (DX11 은 인덱스를 곧바로 걸고 실패를 넘겼고, DX12 는 부서진 인덱스를 건너뛰어 앞 드로우의 인덱스로 그렸다) 한쪽만 고쳐졌다.
     */
    struct SW_API RHIGeometryBindings
    {
        RHIBufferBinding _arrVertexSlot[constant::render::kVertexBufferSlotCount];
        RHIBufferBinding _index{ makeEmptyIndexBinding() };

        /** @brief 비운 인덱스 바인딩입니다. 초기값 · 잘못된 폭 · 버퍼 제거가 같은 값을 쓴다(셋이 따로 적혀 있었다). */
        static RHIBufferBinding makeEmptyIndexBinding() { return RHIBufferBinding{ nullptr, sizeof( uint32 ), 0, 0 }; }

        /** @brief 정점 슬롯에 겁니다. 범위 밖 슬롯은 오류를 남기고 무시합니다. */
        void setVertexBuffer( uint32 slot, RHIBufferHandle buffer, uint32 stride, uint32 offset );
        /** @brief 인덱스 버퍼를 겁니다. 원소 크기가 2 · 4 가 아니면 오류를 남기고 인덱스 버퍼를 비웁니다(다음 인덱스 드로우가 버려진다). */
        void setIndexBuffer( RHIBufferHandle buffer, uint32 indexStride, uint32 offset );
        /** @brief 정점 슬롯을 모두 비웁니다(`IRHICommandList::setPipelineState` 계약 — 정점 버퍼는 PSO 뒤에 건다). 인덱스 버퍼는 남긴다. */
        void clearVertexBuffers();
        /** @brief 그 버퍼를 건 칸(정점 · 인덱스)을 모두 비웁니다(버퍼를 지울 때 — 다음 드로우가 지운 핸들을 걸지 않게). */
        void remove( RHIBufferHandle buffer );

        /**
         * @brief PSO 가 읽는 정점 슬롯(@p layout)에만 겁니다. 알림은 그 디바이스의 진단(@p diagnostics — `IRHIDevice::getDrawDiagnostics`)으로 낸다. 슬롯 하나를 실제로 거는 일은 백엔드의 @p bindSlot( slot, binding ) 이 하고, 걸 버퍼가 없으면 false 를 돌려준다.
         * @return 읽는 슬롯이 비었거나 원소 크기가 형식과 다르면(`RHIDrawDiagnostics::validateVertexSlotsBound`), 건 버퍼가 부서졌으면 알리고 false 입니다 — 부르는 쪽은 그 드로우를 버린다.
         */
        template <typename BindSlotFn>
        [[nodiscard]] bool bindVertexBuffersForDraw( const RHIDrawDiagnostics& diagnostics, const RHIVertexLayout& layout, BindSlotFn&& bindSlot ) const
        {
            if ( diagnostics.validateVertexSlotsBound( layout, *this ) == false )
                return false;
            for ( uint32 slot = 0; slot < constant::render::kVertexBufferSlotCount; ++slot )
            {
                if ( ( layout._slotMask & ( 1u << slot ) ) == 0 )
                    continue;
                if ( bindSlot( slot, _arrVertexSlot[slot] ) == false )
                {
                    diagnostics.reportDestroyedVertexBuffer( _arrVertexSlot[slot]._buffer );
                    return false;
                }
            }
            return true;
        }

        /**
         * @brief 인덱스 드로우 때 인덱스 버퍼를 겁니다. 거는 일은 백엔드의 @p bindIndex( binding ) 이 하고, 걸 버퍼가 없으면 false 를 돌려준다.
         * @return 걸지 않았거나 건 버퍼가 부서졌으면 알리고 false 입니다 — 부르는 쪽은 그 드로우를 버린다.
         */
        template <typename BindIndexFn>
        [[nodiscard]] bool bindIndexBufferForDraw( const RHIDrawDiagnostics& diagnostics, BindIndexFn&& bindIndex ) const
        {
            if ( _index._buffer == nullptr )
            {
                diagnostics.reportIndexBufferUnbound();
                return false;
            }
            if ( bindIndex( _index ) == false )
            {
                diagnostics.reportDestroyedIndexBuffer( _index._buffer );
                return false;
            }
            return true;
        }
    };
} // namespace sw
