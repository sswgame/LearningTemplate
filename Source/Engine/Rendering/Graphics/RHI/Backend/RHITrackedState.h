/**
 * @file RHITrackedState.h
 * @brief 텍스처 · 버퍼 레코드의 추적 상태(DX12 리소스 상태 · Vulkan 이미지 레이아웃)를 락 없이 바꾸는 원자값입니다.
 * @details 예전에는 상태를 해시 맵이나 레코드에 두고 배리어마다 디바이스 전역 뮤텍스(DX12 · Vulkan)를 잡았다.
 *          레코드의 값은 "지금까지 제출 순서에 넣은 명령 뒤의 상태" 다. 렌더 스레드가 순서대로 기록하는 리스트는 그 값을 바로 바꾼다. 병렬로 기록하는 리스트는 기록 순서와 제출 순서가
 *          달라 레코드를 바꾸지 않고 제 사본(`RHIListTrackedState`)에서 움직인 뒤, 렌더 스레드가 제출 순서대로 `publish` 한다(언리얼 D3D12RHI 의 리스트별 상태와 제출 때 푸는 대기 배리어).
 *          핸들 테이블이 칸을 옮기므로(넣기 · 꺼내기, 그동안 다른 스레드는 그 칸을 보지 않는다) 복사는 값을 읽어 옮긴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferTransition.h"

namespace sw
{
    /**
     * @brief 32 비트로 담기는 상태 값(@p TState — 열거형 또는 정수) 하나입니다. 기본값은 `TState{}`(DX12 COMMON · Vulkan UNDEFINED 가 모두 0)이다.
     */
    template <typename TState>
    class RHITrackedState
    {
        static_assert( sizeof( TState ) <= sizeof( uint32 ), "RHITrackedState holds a 32-bit state" );

    public:
        RHITrackedState()
            : _value{ TState{} }
        {
        }
        RHITrackedState( const RHITrackedState& other )
            : _value{ other._value.load( std::memory_order_relaxed ) }
        {
        }
        RHITrackedState& operator=( const RHITrackedState& other )
        {
            _value.store( other._value.load( std::memory_order_relaxed ), std::memory_order_relaxed );
            return *this;
        }
        /** @brief 지금 상태입니다. */
        TState load() const { return _value.load( std::memory_order_relaxed ); }
        /** @brief 상태를 덮어씁니다(배리어를 이미 낸 쪽 — 복사 전이 · 업로드 · 버린 프레임 되돌리기). */
        void store( TState state ) { _value.store( state, std::memory_order_relaxed ); }
        /**
         * @brief 상태를 @p desired 로 바꿉니다. 바꿨으면 true 이고 @p outBefore 에 옛 상태를 담는다 — 그 배리어는 부른 쪽이 낸다.
         *        이미 @p desired 면 false 다(다른 워커가 먼저 옮겼거나 옮길 것이 없다).
         */
        bool transitionTo( TState desired, TState& outBefore )
        {
            TState current = _value.load( std::memory_order_relaxed );
            do
            {
                if ( current == desired )
                    return false;
            } while ( _value.compare_exchange_weak( current, desired, std::memory_order_relaxed ) == false );
            outBefore = current;
            return true;
        }
        /**
         * @brief 병렬로 기록한 리스트가 제출 순서에 들어갈 때 @p visit( 지금 상태, @p entry 상태 ) 를 한 번 부르고 상태를 @p exit 로 바꿉니다.
         *        둘이 다르면 부르는 쪽이 리스트 앞에 맞추는 배리어를 낸다.
         */
        template <typename FnVisit>
        void publish( const RHITrackedState& entry, const RHITrackedState& exit, FnVisit&& visit )
        {
            visit( load(), entry.load() );
            store( exit.load() );
        }

    private:
        atomic<TState> _value;
    };

    /**
     * @class RHITrackedSubresourceState
     * @brief 텍스처의 추적 상태를 서브리소스(밉 × 면) 단위로 듭니다. 모두 같으면 값 하나, 갈라지면 서브리소스마다 하나입니다.
     * @details 예전 `RHITrackedState` 는 자원 하나에 값 하나라 밉 하나만 렌더 타깃으로 쓰는 다운샘플 체인 · 면 하나에 그리는 큐브는 전체를 옮겨야 했다.
     *          언리얼 `FD3D12ResourceState`(전체 + 필요하면 서브리소스 배열)와 같은 모양이다. 서브리소스 번호는 D3D12 `D3D12CalcSubresource` 와 같은 `mip + slice * mipCount` 다.
     *          확인과 바꾸기를 한 덩어리로 묶는 보장은 `RHITrackedState` 와 같다. 비교 교환 대신 칸마다 스핀락이다(병렬로 기록하는 리스트는 사본을 뜰 때만 잡는다).
     *          핸들 테이블이 칸을 옮기므로 복사는 값을 읽어 옮긴다.
     */
    template <typename TState>
    class RHITrackedSubresourceState
    {
        static_assert( sizeof( TState ) <= sizeof( uint32 ), "RHITrackedSubresourceState holds 32-bit states" );

    public:
        /** @brief 서브리소스 번호 자리에 이 값이 오면 "자원 전체" 다(D3D12 `ALL_SUBRESOURCES` 와 같은 뜻). */
        static constexpr uint32 kWholeResource = 0xFFFFFFFFu;

        RHITrackedSubresourceState() = default;
        RHITrackedSubresourceState( const RHITrackedSubresourceState& other ) { copyFrom( other ); }
        RHITrackedSubresourceState& operator=( const RHITrackedSubresourceState& other )
        {
            if ( this != &other )
                copyFrom( other );
            return *this;
        }

        /** @brief 밉 수 · 면 수를 정하고 전체를 @p state 로 둡니다. 자원을 만들 때 한 번 부른다. */
        void initialize( uint16 mipCount, uint16 sliceCount, TState state )
        {
            scoped_lock<spin_lock> lock{ _lock };
            _mipCount   = mipCount > 0 ? mipCount : 1u;
            _sliceCount = sliceCount > 0 ? sliceCount : 1u;
            _whole      = state;
            _listState.clear();
        }

        /** @brief 모든 서브리소스가 같은 상태면 그 값과 true, 갈라졌으면 false 입니다. */
        [[nodiscard]] bool tryLoadWhole( TState& outState ) const
        {
            scoped_lock<spin_lock> lock{ _lock };
            outState = _whole;
            return _listState.empty();
        }

        /** @brief 전체를 @p state 로 덮어씁니다(배리어를 이미 낸 쪽). */
        void storeWhole( TState state )
        {
            scoped_lock<spin_lock> lock{ _lock };
            _whole = state;
            _listState.clear();
        }

        /** @brief 상태가 @p from 인 서브리소스를 모두 @p to 로 덮어씁니다. */
        void replace( TState from, TState to )
        {
            scoped_lock<spin_lock> lock{ _lock };
            if ( _whole == from )
                _whole = to;
            for ( TState& state : _listState )
            {
                if ( state == from )
                    state = to;
            }
            if ( _listState.empty() == false )
                collapseIfUniform();
        }

        /**
         * @brief 병렬로 기록한 리스트가 제출 순서에 들어갈 때 서브리소스마다 @p visit( subresourceIndex, 지금 상태, @p entry 상태 ) 를 부르고 상태를 @p exit 로 바꿉니다.
         *        둘 다 갈라지지 않았으면 `kWholeResource` 로 한 번이다. 둘이 다르면 부르는 쪽이 리스트 앞에 맞추는 배리어를 낸다.
         * @details @p entry · @p exit 는 기록을 끝낸 리스트의 사본이라 부른 스레드만 본다.
         */
        template <typename FnVisit>
        void publish( const RHITrackedSubresourceState& entry, const RHITrackedSubresourceState& exit, FnVisit&& visit )
        {
            scoped_lock<spin_lock> lock{ _lock };
            const bool             bWhole = _listState.empty() && entry._listState.empty();
            const uint32           count  = bWhole ? 1u : static_cast<uint32>( _mipCount ) * _sliceCount;
            for ( uint32 index = 0; index < count; ++index )
            {
                const TState current  = _listState.empty() ? _whole : _listState[index];
                const TState expected = entry._listState.empty() ? entry._whole : entry._listState[index];
                visit( bWhole ? kWholeResource : index, current, expected );
            }
            _whole     = exit._whole;
            _listState = exit._listState;
        }

        /**
         * @brief @p range 를 @p desired 로 옮기고, 낼 배리어마다 @p emit( subresourceIndex, before ) 를 부릅니다. 낸 수를 돌려줍니다.
         * @details 모두 같은 상태에서 전체를 옮기면 배리어 하나(`kWholeResource`)다. 일부만 옮기면 서브리소스마다 하나이고, 옮긴 뒤 모두 같아지면 값 하나로 접는다.
         *          이미 @p desired 인 서브리소스는 배리어를 내지 않는다(다른 워커가 먼저 옮겼다).
         */
        template <typename FnEmit>
        uint32 transitionTo( const RHISubresourceRange& range, TState desired, FnEmit&& emit )
        {
            scoped_lock<spin_lock> lock{ _lock };
            const uint32           mipEnd   = clampEnd( range._firstMip, range._mipCount, _mipCount );
            const uint32           sliceEnd = clampEnd( range._firstSlice, range._sliceCount, _sliceCount );
            const bool             bWhole   = range._firstMip == 0 && mipEnd == _mipCount && range._firstSlice == 0 && sliceEnd == _sliceCount;
            if ( _listState.empty() )
            {
                if ( _whole == desired )
                    return 0;
                if ( bWhole )
                {
                    emit( kWholeResource, _whole );
                    _whole = desired;
                    return 1;
                }
                _listState.assign( static_cast<size_t>( _mipCount ) * _sliceCount, _whole );
            }
            uint32 emitCount{ 0 };
            for ( uint32 slice = range._firstSlice; slice < sliceEnd; ++slice )
            {
                for ( uint32 mip = range._firstMip; mip < mipEnd; ++mip )
                {
                    const uint32 subresource = mip + slice * _mipCount;
                    TState&      state       = _listState[subresource];
                    if ( state == desired )
                        continue;
                    emit( subresource, state );
                    state = desired;
                    ++emitCount;
                }
            }
            collapseIfUniform();
            return emitCount;
        }

        /**
         * @brief 지금 상태를 @p visit( subresourceIndex, state ) 로 훑습니다. 모두 같으면 `kWholeResource` 로 한 번, 갈라졌으면 서브리소스마다 한 번입니다.
         * @details 기록 경로 밖에서 잠시 다른 상태로 옮겼다가 되돌리는 일(전송 리스트의 복사)이 쓴다 — 추적 값은 바꾸지 않는다.
         */
        template <typename FnVisit>
        void forEachState( FnVisit&& visit ) const
        {
            scoped_lock<spin_lock> lock{ _lock };
            if ( _listState.empty() )
            {
                visit( kWholeResource, _whole );
                return;
            }
            for ( uint32 subresource = 0; subresource < _listState.size(); ++subresource )
            {
                visit( subresource, _listState[subresource] );
            }
        }

    private:
        static uint32 clampEnd( uint16 first, uint16 count, uint16 total )
        {
            const uint32 end = count == RHISubresourceRange::kAll ? total : static_cast<uint32>( first ) + count;
            return end < total ? end : total;
        }

        void collapseIfUniform()
        {
            for ( const TState state : _listState )
            {
                if ( state != _listState[0] )
                    return;
            }
            _whole = _listState[0];
            _listState.clear();
        }

        void copyFrom( const RHITrackedSubresourceState& other )
        {
            scoped_lock<spin_lock> otherLock{ other._lock };
            _mipCount   = other._mipCount;
            _sliceCount = other._sliceCount;
            _whole      = other._whole;
            _listState  = other._listState;
        }

    private:
        /** @brief 인라인으로 드는 서브리소스 수입니다. 병렬로 기록하는 리스트가 사본을 프레임마다 새로 만들므로, 2D 텍스처의 밉 사슬(16384 는 밉 15)은 힙 없이 든다. 밉이 있는 큐브 · 배열은 넘쳐 힙으로 간다. */
        static constexpr size_t kInlineSubresourceCount = 16;

        mutable spin_lock                             _lock;
        uint16                                        _mipCount{ 1 };
        uint16                                        _sliceCount{ 1 };
        TState                                        _whole{};
        small_vector<TState, kInlineSubresourceCount> _listState; ///< 갈라졌을 때만 서브리소스마다 하나(`mip + slice * _mipCount`). 모두 같으면 비운다
    };

    /**
     * @struct RHIListTrackedState
     * @brief 병렬로 기록하는 커맨드 리스트 하나가 든, 자원 하나의 상태 사본(@p TTracked — 위 두 형식)입니다. 리스트가 그 자원을 처음 만질 때 레코드에서 만든다.
     * @details 기록하는 워커는 앞에 제출될 리스트가 그 자원을 어느 상태로 남기는지 모른다. 그래서 첫 전이는 배리어를 내지 않고 "이 상태로 시작한다" 고만 적고(`require`), 실제 상태에서 그
     *          상태로 가는 배리어는 제출할 때 `TTracked::publish` 가 알려 리스트 앞에 들어간다. 뒤 전이는 `_exit` 에서 출발한다. 레코드의 값은 병렬 구간 동안 바뀌지 않아 어느 워커가 먼저
     *          기록해도 같은 배리어가 나온다.
     */
    template <typename TTracked>
    struct RHIListTrackedState
    {
        TTracked _entry; ///< 이 리스트의 첫 명령 앞에서 자원이 있어야 하는 상태
        TTracked _exit;  ///< 지금까지 기록한 배리어 뒤의 상태(제출하면 레코드의 상태가 된다)

        explicit RHIListTrackedState( const TTracked& resource )
            : _entry{ resource }
            , _exit{ resource }
        {
        }
        /** @brief 이 리스트가 자원을 @p desired 상태로 받는다고 적습니다(`RHITrackedState`). 만든 직후의 첫 전이가 부릅니다. */
        template <typename TState>
        void require( TState desired )
        {
            _entry.store( desired );
            _exit.store( desired );
        }
        /**
         * @brief 이 리스트가 @p range 를 @p desired 상태로 받는다고 적습니다(`RHITrackedSubresourceState`). 만든 직후의 첫 전이가 부릅니다.
         * @details 범위 밖의 서브리소스는 레코드의 상태로 받는다. 다만 처음 상태(`TState{}`)로는 받지 않는다 — Vulkan UNDEFINED 에서 출발하는 전이는 앞 리스트가 그 사이 쓴 내용을 버린다.
         */
        template <typename TState>
        void require( const RHISubresourceRange& range, TState desired )
        {
            _entry.replace( TState{}, desired );
            _entry.transitionTo( range, desired, []( uint32, TState ) {} );
            _exit = _entry;
        }
    };
} // namespace sw
