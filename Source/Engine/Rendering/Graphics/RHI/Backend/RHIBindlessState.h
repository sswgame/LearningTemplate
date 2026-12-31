/**
 * @file RHIBindlessState.h
 * @brief 그래픽 백엔드의 bindless 번호 공간 셋(텍스처 · 버퍼 · UAV)과 그 잠금입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/scoped_lock.h"

#include "Engine/Rendering/Graphics/RHI/Backend/RHIBindlessRegistry.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"

namespace sw
{
    /**
     * @struct RHIBindlessState
     * @brief 텍스처 SRV · 버퍼 · UAV 등록표 셋과 그것을 지키는 잠금입니다. 등록 · 해제 · 예약은 배타, 읽기(바인딩 · 점유)는 공유 잠금이고 생존 진단(`isLive`)은 잠금이 없다.
     * @details @p TReuse 는 비운 번호를 다시 내는 때다. 기록 때 번호를 자원으로 푸는 백엔드(DX11 · GL · WebGPU)는 `Immediately`, 디스크립터 힙 · 세트를
     *          GPU 가 읽는 백엔드(DX12 · Vulkan)는 `AfterFence` 다. `AfterFence` 의 해제는 펜스 뒤 회수를 맡는 콜백을 받는 꼴만 컴파일된다 — 콜백 없는
     *          꼴로는 번호를 비울 수 없다. 디스크립터를 쓰는 등록 · 다시 묶기는 백엔드가 `_mutex` 를 직접 쥐고 표를 부른다(쓰기와 표 갱신이 한 임계 구역).
     *          언리얼 `FRHIDescriptorAllocator` 처럼 번호 관리를 백엔드 밖 한 곳에 둔다.
     */
    template <typename TTextureEntry, typename TBufferEntry, typename TUAVEntry, typename TTextureOwnerOf = RHIBindlessOwnerOf<TTextureEntry>,
              typename TBufferOwnerOf = RHIBindlessOwnerOf<TBufferEntry>, RHIBindlessReuse TReuse = RHIBindlessReuse::Immediately>
    struct RHIBindlessState
    {
        mutable RHIBindlessMutex                            _mutex;
        RHIBindlessRegistry<TTextureEntry, TTextureOwnerOf> _texture;
        RHIBindlessRegistry<TBufferEntry, TBufferOwnerOf>   _buffer;
        RHIBindlessRegistry<TUAVEntry>                      _uav;

        // 집합체로 두면 `_bindless{}` 가 표를 복사 목록 초기화해 explicit 생성자를 고르지 못한다 — 표마다 직접 초기화한다.
        RHIBindlessState()
            : _mutex{}
            , _texture{}
            , _buffer{}
            , _uav{}
        {
        }
        /** @brief 표마다 디스크립터 배열 크기가 있는 백엔드(Vulkan)입니다. UAV 표는 [@p uavFirstIndex, @p uavCapacity) 를 낸다. */
        RHIBindlessState( uint32 textureCapacity, uint32 bufferCapacity, uint32 uavCapacity, uint32 uavFirstIndex )
            : _mutex{}
            , _texture{ textureCapacity }
            , _buffer{ bufferCapacity }
            , _uav{ uavCapacity, uavFirstIndex }
        {
        }
        /** @brief 표 셋이 번호 공간 하나(힙 하나)를 나누는 백엔드(DX12)입니다. @p sharedAllocator 는 이 객체보다 오래 살고 비우기는 그 주인이 한다. */
        explicit RHIBindlessState( RHIBindlessIndexAllocator& sharedAllocator )
            : _mutex{}
            , _texture{ sharedAllocator }
            , _buffer{ sharedAllocator }
            , _uav{ sharedAllocator }
        {
        }

        /** @brief 텍스처 칸 @p entry 를 등록합니다. 표가 차면 kInvalidDescriptorIndex 다. */
        [[nodiscard]] RHIDescriptorIndex registerTexture( const TTextureEntry& entry ) { return allocateIn( _texture, entry ); }
        /** @brief 버퍼 SRV 칸 @p entry 를 등록합니다. 표가 차면 kInvalidDescriptorIndex 다. */
        [[nodiscard]] RHIDescriptorIndex registerBuffer( const TBufferEntry& entry ) { return allocateIn( _buffer, entry ); }
        /** @brief UAV 칸 @p entry 를 등록합니다. 표가 차면 kInvalidDescriptorIndex 다. */
        [[nodiscard]] RHIDescriptorIndex registerUAV( const TUAVEntry& entry ) { return allocateIn( _uav, entry ); }
        /** @brief 텍스처 번호 @p index 를 비웁니다. 산 칸이 아니면(이중 해제 · 다른 공간의 번호) false 다. */
        [[nodiscard]] bool unregisterTexture( RHIDescriptorIndex index )
        {
            static_assert( TReuse == RHIBindlessReuse::Immediately, "AfterFence 표는 펜스 뒤 회수 콜백을 받는 꼴을 쓴다" );
            return releaseIn( _texture, index, []( RHIDescriptorIndex ) {} );
        }
        /** @brief 버퍼 번호 @p index 를 비웁니다. 산 칸이 아니면 false 다. */
        [[nodiscard]] bool unregisterBuffer( RHIDescriptorIndex index )
        {
            static_assert( TReuse == RHIBindlessReuse::Immediately, "AfterFence 표는 펜스 뒤 회수 콜백을 받는 꼴을 쓴다" );
            return releaseIn( _buffer, index, []( RHIDescriptorIndex ) {} );
        }
        /** @brief UAV 번호 @p index 를 비웁니다. 산 칸이 아니면 false 다. */
        [[nodiscard]] bool unregisterUAV( RHIDescriptorIndex index )
        {
            static_assert( TReuse == RHIBindlessReuse::Immediately, "AfterFence 표는 펜스 뒤 회수 콜백을 받는 꼴을 쓴다" );
            return releaseIn( _uav, index, []( RHIDescriptorIndex ) {} );
        }
        /** @brief 텍스처 번호를 비우고, 비웠으면 같은 배타 잠금 아래에서 @p fnFreed( index ) 를 부릅니다(`AfterFence` 의 회수 예약). */
        template <typename FnFreed>
        [[nodiscard]] bool unregisterTexture( RHIDescriptorIndex index, FnFreed&& fnFreed )
        {
            return releaseIn( _texture, index, fnFreed );
        }
        /** @brief 버퍼 번호 판입니다. */
        template <typename FnFreed>
        [[nodiscard]] bool unregisterBuffer( RHIDescriptorIndex index, FnFreed&& fnFreed )
        {
            return releaseIn( _buffer, index, fnFreed );
        }
        /** @brief UAV 번호 판입니다. */
        template <typename FnFreed>
        [[nodiscard]] bool unregisterUAV( RHIDescriptorIndex index, FnFreed&& fnFreed )
        {
            return releaseIn( _uav, index, fnFreed );
        }
        /** @brief 산 텍스처 번호 @p index 가 @p entry 를 가리키게 합니다(`RHIBindlessRegistry::rebind`). */
        [[nodiscard]] bool rebindTexture( RHIDescriptorIndex index, const TTextureEntry& entry )
        {
            unique_lock<RHIBindlessMutex> lock{ _mutex };
            return _texture.rebind( index, entry );
        }
        /** @brief 예약한 텍스처 번호 @p index 에 @p entry 를 넣습니다. 예약한 번호는 받은 쪽(텍스처 캐시)의 것이라 빌린 칸이다. */
        [[nodiscard]] bool activateReservedTexture( RHIDescriptorIndex index, const TTextureEntry& entry )
        {
            unique_lock<RHIBindlessMutex> lock{ _mutex };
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
         * @brief 버퍼 @p buffer 가 가진 버퍼 · UAV 번호를 모두 비웁니다(버퍼를 부술 때 — 백엔드 공통 계약, `IRHIDevice::registerBindlessTexture`).
         * @details 놓친 표가 있으면 번호가 부순 자원을 가리킨 채 남으므로 표 둘을 한 자리에서 놓는다. 같은 잠금 아래에서 놓기 횟수를 올린다(`findChangeSerial`).
         */
        void releaseOwnedBy( RHIBufferHandle buffer )
        {
            static_assert( TReuse == RHIBindlessReuse::Immediately, "AfterFence 표는 펜스 뒤 회수 콜백 둘을 받는 꼴을 쓴다" );
            unique_lock<RHIBindlessMutex> lock{ _mutex };
            const auto                    ignore = []( RHIDescriptorIndex ) {};
            _buffer.unregisterBuffer( TReuse, buffer, ignore );
            _uav.unregisterBuffer( TReuse, buffer, ignore );
            ++_ownerReleaseSerial;
        }
        /** @brief 텍스처 @p texture 가 가진 텍스처 · UAV 번호를 모두 비웁니다(텍스처를 부술 때). */
        void releaseOwnedBy( RHITextureHandle texture )
        {
            static_assert( TReuse == RHIBindlessReuse::Immediately, "AfterFence 표는 펜스 뒤 회수 콜백 둘을 받는 꼴을 쓴다" );
            unique_lock<RHIBindlessMutex> lock{ _mutex };
            const auto                    ignore = []( RHIDescriptorIndex ) {};
            _texture.unregisterTexture( TReuse, texture, ignore );
            _uav.unregisterTexture( TReuse, texture, ignore );
            ++_ownerReleaseSerial;
        }
        /** @brief 버퍼의 번호를 모두 비우며 비운 칸마다 @p fnFreedBuffer · @p fnFreedUAV( index ) 를 배타 잠금 아래에서 부릅니다(`AfterFence` 의 회수 예약). */
        template <typename FnFreedBuffer, typename FnFreedUAV>
        void releaseOwnedBy( RHIBufferHandle buffer, FnFreedBuffer&& fnFreedBuffer, FnFreedUAV&& fnFreedUAV )
        {
            unique_lock<RHIBindlessMutex> lock{ _mutex };
            _buffer.unregisterBuffer( TReuse, buffer, fnFreedBuffer );
            _uav.unregisterBuffer( TReuse, buffer, fnFreedUAV );
        }
        /** @brief 텍스처 판입니다. */
        template <typename FnFreedTexture, typename FnFreedUAV>
        void releaseOwnedBy( RHITextureHandle texture, FnFreedTexture&& fnFreedTexture, FnFreedUAV&& fnFreedUAV )
        {
            unique_lock<RHIBindlessMutex> lock{ _mutex };
            _texture.unregisterTexture( TReuse, texture, fnFreedTexture );
            _uav.unregisterTexture( TReuse, texture, fnFreedUAV );
        }
        /** @brief 텍스처 번호 하나만 받습니다(칸 값은 그대로라 기록 경로의 풀이에 닿지 않는다 — 어느 스레드든). 표가 차면 kInvalidDescriptorIndex 다. */
        [[nodiscard]] RHIDescriptorIndex reserveTextureIndex()
        {
            unique_lock<RHIBindlessMutex> lock{ _mutex };
            return _texture.reserveIndex();
        }
        /**
         * @brief @p space 의 @p index 가 산 칸인지 봅니다(`IRHIDevice::isBindlessIndexLive`). 잠금이 없다 — 병렬 기록 중 드로우마다 묻는 개발 검사가 부른다.
         * @details 번호를 받아 온 쪽은 등록이 끝난 뒤에 그 번호를 넘겨받았으므로 생존 깃발이 보인다. 해제와 겹친 조회는 앞뒤 어느 값이든 받는데, 잠금이 있어도
         *          같았다(잠금은 줄만 세우고 드로우와 해제의 차례를 정하지 않았다). 깃발만 읽고 자원은 만지지 않는다.
         */
        bool isLive( RHIViewableType space, RHIDescriptorIndex index ) const
        {
            return space == RHIViewableType::Texture ? _texture.isLive( index ) : _buffer.isLive( index );
        }
        /**
         * @brief 번호가 가리키는 것이 바뀌었을 수 있으면 달라지는 값입니다(공유 잠금). 표 셋의 변경 시리얼과 자원 놓기(`releaseOwnedBy`) 횟수의 합이고, 넷 다 오르기만 한다.
         * @details 놓기 횟수는 빌린 칸 때문이다 — 빌린 번호는 자원을 부숴도 칸이 남아 표 시리얼이 오르지 않는다.
         */
        uint64 findChangeSerial() const
        {
            shared_lock<RHIBindlessMutex> lock{ _mutex };
            return _texture.getChangeSerial() + _buffer.getChangeSerial() + _uav.getChangeSerial() + _ownerReleaseSerial;
        }
        /** @brief 표 셋의 점유를 @p outValue 에 더합니다(`IRHIDevice::collectBindlessOccupancy`). */
        void collectOccupancy( RHIBindlessSpaceOccupancy& outValue ) const
        {
            shared_lock<RHIBindlessMutex> lock{ _mutex };
            outValue.addReadRegistry( _texture.getOccupancy() );
            outValue.addReadRegistry( _buffer.getOccupancy() );
            outValue.addUAVRegistry( _uav.getOccupancy() );
        }

    private:
        template <typename TRegistry, typename TEntry>
        RHIDescriptorIndex allocateIn( TRegistry& registry, const TEntry& entry )
        {
            unique_lock<RHIBindlessMutex> lock{ _mutex };
            return registry.allocate( entry );
        }
        template <typename TRegistry>
        auto findIn( const TRegistry& registry, RHIDescriptorIndex index ) const
        {
            shared_lock<RHIBindlessMutex> lock{ _mutex };
            return registry.get( index );
        }
        template <typename TRegistry, typename FnFreed>
        bool releaseIn( TRegistry& registry, RHIDescriptorIndex index, FnFreed&& fnFreed )
        {
            unique_lock<RHIBindlessMutex> lock{ _mutex };
            if ( registry.release( index, TReuse ) == false )
                return false;
            fnFreed( index );
            return true;
        }

    private:
        uint64 _ownerReleaseSerial SW_GUARDED_BY( _mutex ){ 0 }; ///< `releaseOwnedBy( 자원 )` 횟수
    };
} // namespace sw
