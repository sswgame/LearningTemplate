/**
 * @file RHIBindlessState.h
 * @brief 번호를 기록 때 자원으로 푸는 백엔드(DX11 · GL · WebGPU)의 bindless 번호 공간 셋과 그 잠금입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/ScopedLock.h"

#include "Engine/Graphics/RHI/Backend/RHIBindlessRegistry.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"

namespace sw
{
    /**
     * @struct RHIBindlessState
     * @brief 텍스처 SRV · 버퍼 · UAV 등록표 셋과 그것을 지키는 잠금입니다. 등록 · 해제 · 예약은 배타, 읽기(바인딩 · 생존 진단 · 점유)는 공유 잠금이다.
     * @details 이 백엔드들은 기록 때 번호를 뷰 · 이름으로 풀므로 비운 번호를 바로 다시 쓴다(`RHIBindlessReuse::Immediately`). 등록 · 다시 묶기 · 해제 · 예약 · 생존 · 점유는
     *          백엔드마다 글자까지 같아 잠금과 함께 여기 둔다. 백엔드는 칸 값만 정해 넘긴다(기록 경로의 칸 읽기 · 장치 종료의 비우기만 `_mutex` 를 직접 쥔다).
     *          Vulkan(해제가 펜스 뒤 · UAV 표 둘)과 DX12(SRV/CBV 한 표 · CPU 핸들)는 모양이 달라 쓰지 않는다. 언리얼 `FRHIDescriptorAllocator` 처럼 번호 관리를 백엔드 밖 한 곳에 둔다.
     */
    template <typename TTextureEntry, typename TBufferEntry, typename TUAVEntry, typename TTextureOwnerOf = RHIBindlessOwnerOf<TTextureEntry>>
    struct RHIBindlessState
    {
        mutable RHIBindlessMutex                            _mutex;
        RHIBindlessRegistry<TTextureEntry, TTextureOwnerOf> _texture;
        RHIBindlessRegistry<TBufferEntry>                   _buffer;
        RHIBindlessRegistry<TUAVEntry>                      _uav;

        // 집합체로 두면 `_bindless{}` 가 표를 복사 목록 초기화해 explicit 생성자를 고르지 못한다 — 표마다 직접 초기화한다.
        RHIBindlessState()
            : _mutex{}
            , _texture{}
            , _buffer{}
            , _uav{}
        {
        }

        /** @brief 텍스처 칸 @p entry 를 등록합니다. 표가 차면 kInvalidDescriptorIndex 다. */
        [[nodiscard]] RHIDescriptorIndex registerTexture( const TTextureEntry& entry ) { return allocateIn( _texture, entry ); }
        /** @brief 버퍼 SRV 칸 @p entry 를 등록합니다. 표가 차면 kInvalidDescriptorIndex 다. */
        [[nodiscard]] RHIDescriptorIndex registerBuffer( const TBufferEntry& entry ) { return allocateIn( _buffer, entry ); }
        /** @brief UAV 칸 @p entry 를 등록합니다. 표가 차면 kInvalidDescriptorIndex 다. */
        [[nodiscard]] RHIDescriptorIndex registerUAV( const TUAVEntry& entry ) { return allocateIn( _uav, entry ); }
        /** @brief 텍스처 번호 @p index 를 비웁니다. 산 칸이 아니면(이중 해제 · 다른 공간의 번호) false 다. */
        [[nodiscard]] bool releaseTexture( RHIDescriptorIndex index ) { return releaseIn( _texture, index ); }
        /** @brief 버퍼 번호 @p index 를 비웁니다. 산 칸이 아니면 false 다. */
        [[nodiscard]] bool releaseBuffer( RHIDescriptorIndex index ) { return releaseIn( _buffer, index ); }
        /** @brief UAV 번호 @p index 를 비웁니다. 산 칸이 아니면 false 다. */
        [[nodiscard]] bool releaseUAV( RHIDescriptorIndex index ) { return releaseIn( _uav, index ); }
        /** @brief 산 텍스처 번호 @p index 가 @p entry 를 가리키게 합니다(`RHIBindlessRegistry::rebind`). */
        [[nodiscard]] bool rebindTexture( RHIDescriptorIndex index, const TTextureEntry& entry )
        {
            UniqueLock<RHIBindlessMutex> lock{ _mutex };
            return _texture.rebind( index, entry );
        }
        /** @brief 예약한 텍스처 번호 @p index 에 @p entry 를 넣습니다. 예약한 번호는 받은 쪽(텍스처 캐시)의 것이라 빌린 칸이다. */
        [[nodiscard]] bool activateReservedTexture( RHIDescriptorIndex index, const TTextureEntry& entry )
        {
            UniqueLock<RHIBindlessMutex> lock{ _mutex };
            return _texture.assign( index, entry, RHIBindlessLink::Borrowed );
        }
        /**
         * @brief 텍스처 번호 @p index 의 칸 사본입니다(공유 잠금). 산 칸이 아니면 빈 값이다. 기록 경로가 번호를 자원으로 풀 때 부른다.
         * @details 값으로 돌려준다 — 포인터는 다른 스레드의 등록이 표를 늘리면 매달린다.
         */
        [[nodiscard]] TTextureEntry findTexture( RHITextureSRVIndex index ) const { return findIn( _texture, index ); }
        /** @brief 버퍼 번호 @p index 의 칸 사본입니다. 산 칸이 아니면 빈 값이다. */
        [[nodiscard]] TBufferEntry findBuffer( RHIBufferSRVIndex index ) const { return findIn( _buffer, index ); }
        /** @brief UAV 번호 @p index 의 칸 사본입니다. 산 칸이 아니면 빈 값이다. */
        [[nodiscard]] TUAVEntry findUAV( RHIUnorderedAccessIndex index ) const { return findIn( _uav, index ); }
        /**
         * @brief 버퍼 @p buffer 가 가진 버퍼 · UAV 번호를 모두 비웁니다(버퍼를 부술 때 — 백엔드 셋의 같은 계약, `IRHIDevice::registerBindlessTexture`).
         * @details 같은 배타 잠금 아래에서 @p fnUnderLock() 을 부른다. 잠금 밖으로 빼면 경쟁인 일(WebGPU 의 파괴 시리얼)이 쓴다.
         *          놓친 표가 있으면 번호가 부순 자원을 가리킨 채 남으므로 표 둘을 한 자리에서 놓는다.
         */
        template <typename FnUnderLock>
        void releaseOwnedBy( RHIBufferHandle buffer, FnUnderLock&& fnUnderLock )
        {
            UniqueLock<RHIBindlessMutex> lock{ _mutex };
            const auto                   ignore = []( RHIDescriptorIndex ) {};
            _buffer.releaseBuffer( RHIBindlessReuse::Immediately, buffer, ignore );
            _uav.releaseBuffer( RHIBindlessReuse::Immediately, buffer, ignore );
            fnUnderLock();
        }
        /** @brief 텍스처 @p texture 가 가진 텍스처 · UAV 번호를 모두 비웁니다(텍스처를 부술 때). @p fnUnderLock 은 버퍼 판과 같다. */
        template <typename FnUnderLock>
        void releaseOwnedBy( RHITextureHandle texture, FnUnderLock&& fnUnderLock )
        {
            UniqueLock<RHIBindlessMutex> lock{ _mutex };
            const auto                   ignore = []( RHIDescriptorIndex ) {};
            _texture.releaseTexture( RHIBindlessReuse::Immediately, texture, ignore );
            _uav.releaseTexture( RHIBindlessReuse::Immediately, texture, ignore );
            fnUnderLock();
        }
        template <typename THandle>
        void releaseOwnedBy( THandle handle )
        {
            releaseOwnedBy( handle, []() {} );
        }
        /** @brief 텍스처 번호 하나만 받습니다(칸 값은 그대로라 기록 경로의 풀이에 닿지 않는다 — 어느 스레드든). 표가 차면 kInvalidDescriptorIndex 다. */
        [[nodiscard]] RHIDescriptorIndex reserveTextureIndex()
        {
            UniqueLock<RHIBindlessMutex> lock{ _mutex };
            return _texture.reserveIndex();
        }
        /** @brief @p space 의 @p index 가 산 칸인지 봅니다(`IRHIDevice::isBindlessIndexLive`). */
        bool isLive( RHIBindlessIndexSpace space, RHIDescriptorIndex index ) const
        {
            ScopedSharedLock<RHIBindlessMutex> lock{ _mutex };
            return space == RHIBindlessIndexSpace::Texture ? _texture.isLive( index ) : _buffer.isLive( index );
        }
        /** @brief 표 셋의 점유를 @p out 에 더합니다(`IRHIDevice::collectBindlessOccupancy`). */
        void collectOccupancy( RHIBindlessSpaceOccupancy& out ) const
        {
            ScopedSharedLock<RHIBindlessMutex> lock{ _mutex };
            out.addReadRegistry( _texture.getOccupancy() );
            out.addReadRegistry( _buffer.getOccupancy() );
            out.addUAVRegistry( _uav.getOccupancy() );
        }

    private:
        template <typename TRegistry, typename TEntry>
        RHIDescriptorIndex allocateIn( TRegistry& registry, const TEntry& entry )
        {
            UniqueLock<RHIBindlessMutex> lock{ _mutex };
            return registry.allocate( entry );
        }
        template <typename TRegistry>
        auto findIn( const TRegistry& registry, RHIDescriptorIndex index ) const
        {
            ScopedSharedLock<RHIBindlessMutex> lock{ _mutex };
            return registry.get( index );
        }
        template <typename TRegistry>
        bool releaseIn( TRegistry& registry, RHIDescriptorIndex index )
        {
            UniqueLock<RHIBindlessMutex> lock{ _mutex };
            return registry.release( index, RHIBindlessReuse::Immediately );
        }
    };
} // namespace sw
