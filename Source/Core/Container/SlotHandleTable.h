/**
 * @file SlotHandleTable.h
 * @brief SlotHandle 로 T 슬롯을 보관하는 테이블입니다. 핸들의 기본값은 무효입니다.
 * @details 핸들 표 한 벌: 빈 칸 재사용 정책은 `IDAllocator<uint32, IDPolicy::Reuse>`(LIFO), 낡은 핸들 가리기는 슬롯의 세대, 주소 고정은 `PagedArray` 가 맡습니다.
 *          맨 인덱스만 필요하면(셰이더에 넘기는 bindless 번호 · 결정적 저장 바이트에 드는 슬롯 순서) `IDAllocator<uint32, IDPolicy::Reuse>` 를 바로 쓰고,
 *          다시 쓰면 안 되는 id 는 `IDAllocator` 입니다(언리얼 `TSparseArray` + 세대 핸들 · 유니티 `Entity`(index, version) 와 같은 자리).
 *          잠금 정책(`SlotTableSync`)이 둘입니다: `Internal`(기본 — 표가 뮤텍스를 들고 `find` 은 락 없이 원자값으로 읽는다)과
 *          `External`(부르는 쪽이 제 잠금 · 스레드 하나로 지킨다 — 뮤텍스 · 원자값 없이 같은 규칙). 칸 번호 + 세대를 손으로 짜지 않는다.
 *          칸 번호를 표가 내지 않고 바깥이 정한 영속 키(게임 오브젝트 id)로 고르는 포인터 표는 핸들 자리에 `SlotKeyedBy` 를 주는 특수화다.
 */
#pragma once
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/PagedArray.h"
#include "Core/Container/SlotHandle.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

namespace sw
{
    /** @brief 핸들 표를 누가 지키는지입니다(`SlotHandleTable` 의 정책). */
    enum class SlotTableSync : uint8
    {
        Internal, ///< 표가 제 뮤텍스로 고치기를 직렬화하고, `find` 은 락 없이 동시에 읽는다(RHI 자원 표 — 렌더 스레드가 읽는 동안 게임 스레드가 만든다)
        External, ///< 부르는 쪽이 제 잠금 · 스레드 하나로 모든 호출을 지킨다 — 표는 잠그지 않는다(전송의 망 잠금 · 경로 줄의 잠금 아래에서 쓰는 표)
    };

    namespace internal
    {
        /**
         * @brief 핸들 표 칸의 상태 값(점유 비트 | 세대) 규칙입니다. 두 잠금 정책(`SlotTableSync`)이 이 규칙 하나를 쓴다.
         * @details 점유 여부와 세대를 한 값에 두는 까닭은 기본 정의의 `Slot` 설명에 있다(락 없는 읽기가 load 한 번으로 둘 다 본다).
         */
        struct SlotState
        {
            static constexpr uint32 kOccupiedBit     = 0x8000'0000u; ///< 켜져 있으면 점유 중이다
            static constexpr uint32 kGenerationMask  = 0x7FFF'FFFFu; ///< 나머지 31 비트가 세대다. 0 은 무효 세대다
            static constexpr uint32 kFirstGeneration = 1u;           ///< 새 칸의 세대다. 새 칸의 상태 값은 이것 하나(비어 있음)다

            static constexpr bool   isOccupied( uint32 state ) { return ( state & kOccupiedBit ) != 0; }
            static constexpr uint32 getGeneration( uint32 state ) { return state & kGenerationMask; }
            static constexpr uint32 makeOccupied( uint32 generation ) { return kOccupiedBit | generation; }
            /** @brief 세대 @p generation 의 칸을 비운 상태(빈 칸, 다음 세대)입니다. 점유 해제와 세대 증가를 한 값으로 내야 한 번에 발행된다. */
            static constexpr uint32 makeReleased( uint32 generation ) { return SlotHandle::nextGeneration( generation, kGenerationMask ); }
            /** @brief 세대 @p generation 의 칸을 비우면 세대가 한 바퀴 도는지입니다. 그 칸을 다시 쓰면 한 바퀴 전 핸들이 새 값을 가리키므로 은퇴시킨다. */
            static constexpr bool isRetiredOnRelease( uint32 generation ) { return SlotHandle::isLastGeneration( generation, kGenerationMask ); }
        };
    } // namespace internal

    /**
     * @brief T 슬롯을 세대(generation)와 함께 보관합니다. @p kSync 가 `Internal`(기본)인 정의입니다 — `External` 은 아래 특수화입니다.
     * @details 슬롯 저장소로 `PagedArray` 를 쓰므로 슬롯이 늘어나도 이미 돌려준 원소 주소가 바뀌지 않습니다. 주의: `vector` 로
     *          바꾸면 한 스레드가 `insert()` 로 재할당을 일으킬 때 다른 스레드가 `find()` 으로 받아 둔 포인터가 댕글링 포인터가
     *          됩니다(RHI 백엔드에서 렌더 스레드가 리소스를 그리는 동안 게임 스레드가 리소스를 만들면 바로 이 상황입니다).
     *
     *          동시성 계약: `find` 은 락 없이 동시에 불러도 안전합니다(드로우마다 불리는 뜨거운 경로라 일부러 락을 두지
     *          않았습니다). 나머지(`insert` / `erase` / `take` / `clear` / `forEach*` / `size`)는 내부 뮤텍스로 서로 직렬화됩니다.
     *          락 없는 `find` 이 성립하는 이유는 두 가지입니다. 새 청크는 슬롯을 모두 초기화한 뒤에 발행되고(`PagedArray::getOrCreate`),
     *          슬롯의 점유 여부와 세대는 원자값 하나에 함께 들어 있습니다. 다만 "쓰는 중인 슬롯의 값을 동시에 읽는 것" 까지
     *          막아 주지는 않습니다. 사용 중인 자원을 파괴하지 않을 책임(예: GPU 펜스 기반 지연 해제)은 상위 계층에 있습니다.
     *
     *          재사용 정책(@p TReuseClock): `void`(기본)면 놓은 칸을 곧바로 다시 씁니다(LIFO). 시계 형식을 주면 놓은 칸을 그 시계의 키로 세워 두고,
     *          워터마크가 키에 닿은 뒤에야 다시 씁니다 — 락 없는 `find` 이 준 포인터를 쥔 스레드가 같은 칸의 새 값을 옛 핸들의 값으로 읽지 않게.
     *          시계는 `uint64 getReuseKey() const`(지금 놓는 칸의 키, 놓는 순서로 커진다) · `uint64 getReuseWatermark() const`(키가 이 값 이하면 다시 써도 된다)를
     *          락 없이 답해야 하고 표보다 오래 삽니다(RHI 의 `RHIFrameFenceRing`). 언리얼이 RHI 자원을 프레임 펜스 뒤에 놓는 것과 같은 자리입니다.
     *          RHI 장치의 자원 표가 이 정책을 쓴다. 놓은 칸은 놓을 때 기록 중이던 프레임이 GPU 에서 끝난 뒤(또는 GPU 유휴 대기 뒤)에만 다시 쓰므로, 기록 · 업로드 워커가
     *          한 프레임 안에서 쥔 레코드 포인터가 새 자원의 레코드로 바뀌지 않는다(Godot `RID_Owner` 가 놓은 칸의 검증 번호를 바꾸는 자리, 기억에 의존한 비교).
     *
     *          핸들 형식(@p THandle): 기본은 `SlotHandle` 이다. 종류별 핸들(`RHIBufferHandle` · `RHITextureHandle` …)을 주면 표는 그 종류만 내고 받는다(버퍼 표에 텍스처 핸들을 넘기면
     *          컴파일이 멈춘다). 형식은 `static THandle fromSlot( SlotHandle )` · `SlotHandle getSlot() const` 를 가져야 하고, 찾기마다 불리므로 비트 나누기만 해야 한다.
     */
    template <typename T, SlotTableSync kSync = SlotTableSync::Internal, typename TReuseClock = void, typename THandle = SlotHandle>
    class SlotHandleTable
    {
        static_assert( kSync == SlotTableSync::Internal, "SlotTableSync::External has no deferred reuse policy" );

        /** @brief 놓은 칸을 시계의 워터마크까지 세워 두는지입니다. */
        static constexpr bool kDeferredReuse = std::is_void_v<TReuseClock> == false;
        /** @brief 재사용 시계 형식입니다. 즉시 재사용이면 쓰지 않는 자리 채움입니다. */
        using ReuseClock = std::conditional_t<kDeferredReuse, TReuseClock, uint8>;
        /** @brief 놓은 칸에 옛 값을 남기는지입니다. 지연 재사용이고 값에 소멸할 것이 없을 때만 남긴다(자원의 참조를 세워 두는 동안 쥐지 않는다). */
        static constexpr bool kKeepsValueWhileHeld = kDeferredReuse && std::is_trivially_destructible_v<T>;

    public:
        /** @brief 즉시 재사용 표를 만듭니다. */
        SlotHandleTable()
        {
            static_assert( kDeferredReuse == false, "a deferred-reuse SlotHandleTable needs its reuse clock" );
        }

        /** @brief 지연 재사용 표를 만듭니다. @p reuseClock 은 표보다 오래 삽니다. */
        explicit SlotHandleTable( const ReuseClock& reuseClock )
            : _pReuseClock{ &reuseClock }
        {
            static_assert( kDeferredReuse, "an immediate-reuse SlotHandleTable takes no reuse clock" );
        }

        SlotHandleTable( const SlotHandleTable& )            = delete;
        SlotHandleTable& operator=( const SlotHandleTable& ) = delete;

        /** @brief 값을 넣고 핸들을 반환합니다. */
        THandle insert( T value )
        {
            uint64 reuseWatermark = 0;
            if constexpr ( kDeferredReuse )
                reuseWatermark = _pReuseClock->getReuseWatermark();
            scoped_lock<mutex> lock{ _mutex };
            if constexpr ( kDeferredReuse )
                reuseHeldSlots( reuseWatermark );

            uint32 index{ 0 };
            if ( _freeSlot.tryPop( index ) )
            {
                Slot* pSlot = _listSlot.find( index );
                if ( pSlot == nullptr )
                    return THandle{};
                // 세대는 freeSlot 에서 이미 올려 두었으므로 그대로 쓴다. 옛 핸들은 계속 무효다.
                const uint32 generation = pSlot->generation( std::memory_order_relaxed );
                pSlot->_value           = std::move( value );
                pSlot->_state.store( SlotState::makeOccupied( generation ), std::memory_order_release );
                return THandle::fromSlot( SlotHandle::make( index, generation ) );
            }

            // 새 슬롯은 청크와 함께 초기화된 상태(비어 있음 · 세대 1)로 이미 발행돼 있을 수 있다. 값을 채운 뒤 점유 비트를
            // release 로 켜야, 락 없이 읽는 쪽이 채우는 중인 값을 받지 않는다.
            index       = _slotCount;
            Slot* pSlot = _listSlot.getOrCreate( index );
            if ( pSlot == nullptr )
                return THandle{};
            pSlot->_value = std::move( value );
            pSlot->_state.store( SlotState::makeOccupied( SlotState::kFirstGeneration ), std::memory_order_release );
            ++_slotCount;
            return THandle::fromSlot( SlotHandle::make( index, SlotState::kFirstGeneration ) );
        }

        /** @brief 핸들이 유효하면 슬롯 포인터를, 아니면 nullptr 을 반환합니다. 락을 잡지 않습니다. */
        T* find( THandle handle ) { return const_cast<T*>( static_cast<const SlotHandleTable*>( this )->find( handle ) ); }

        /** @brief 핸들이 유효하면 슬롯 포인터를, 아니면 nullptr 을 반환합니다. 락을 잡지 않습니다. 지연 재사용 표라면 받은 포인터는 그 프레임의 기록 안에서만 쥡니다. */
        const T* find( THandle handle ) const
        {
            const SlotHandle slot = handle.getSlot();
            if ( slot.isValid() == false )
                return nullptr;
            const Slot* pSlot = _listSlot.find( slot.index() );
            if ( pSlot == nullptr )
                return nullptr;
            // 점유 여부와 세대를 한 번에 읽는다. 둘로 나눠 읽으면 그 사이에 erase 가 끼어들어 "점유 중 + 옛 세대" 라는
            // 조합이 보이고, 비워지는 중인 값의 주소를 반환하게 된다.
            if ( pSlot->matches( slot.generation(), std::memory_order_acquire ) == false )
                return nullptr;
            return std::addressof( pSlot->_value );
        }

        /**
         * @brief 칸 @p index 가 점유 중이면 그 칸의 지금 핸들을, 아니면 무효 핸들을 반환합니다. 락을 잡지 않습니다(`find` 과 같은 계약).
         * @details 핸들 전체(64 비트)를 담지 못하는 외부 칸(32 비트 대상의 포인터 크기 사용자 데이터)에 칸 번호만 싣고 되찾을 때 쓴다. 칸의 주인이 그 칸을 비울 때 외부 칸도 함께 지워야 한다.
         */
        [[nodiscard]] THandle findHandle( uint32 index ) const
        {
            const Slot* pSlot = _listSlot.find( index );
            if ( pSlot == nullptr )
                return THandle{};
            const uint32 state = pSlot->_state.load( std::memory_order_acquire );
            if ( SlotState::isOccupied( state ) == false )
                return THandle{};
            return THandle::fromSlot( SlotHandle::make( index, SlotState::getGeneration( state ) ) );
        }

        /** @brief 슬롯을 비우고 세대를 올린 뒤, 꺼낸 값을 outValue 에 담습니다. 핸들이 무효면 false 입니다. */
        [[nodiscard]] bool take( THandle handle, T& outValue )
        {
            const SlotHandle   slot = handle.getSlot();
            scoped_lock<mutex> lock{ _mutex };
            Slot*              pSlot = findOccupiedSlot( slot );
            if ( pSlot == nullptr )
                return false;
            if constexpr ( kKeepsValueWhileHeld )
                outValue = pSlot->_value;
            else
                outValue = std::move( pSlot->_value );
            freeSlot( slot.index(), *pSlot );
            return true;
        }

        /** @brief 핸들이 가리키는 슬롯을 비워 핸들을 무효로 만듭니다. 핸들이 유효했으면 true 입니다(RHI 장치의 같은 핸들 두 번 해제 검사가 본다). */
        bool erase( THandle handle )
        {
            T discarded{}; // 꺼낸 값은 잠금을 놓은 뒤 소멸한다(자원 해제가 표의 뮤텍스를 쥔 채 돌지 않게)
            return take( handle, discarded );
        }

        /** @brief 점유된 슬롯마다 fn(T&) 를 부릅니다. */
        template <typename Fn>
        void forEach( Fn&& fn )
        {
            scoped_lock<mutex> lock{ _mutex };
            for ( uint32 slotIndex = 0; slotIndex < _slotCount; ++slotIndex )
            {
                Slot* pSlot = _listSlot.find( slotIndex );
                if ( pSlot != nullptr && pSlot->isOccupied( std::memory_order_relaxed ) )
                    fn( pSlot->_value );
            }
        }

        /** @brief 점유된 슬롯마다 fn(THandle, T&) 를 부릅니다. */
        template <typename Fn>
        void forEachHandle( Fn&& fn )
        {
            scoped_lock<mutex> lock{ _mutex };
            for ( uint32 slotIndex = 0; slotIndex < _slotCount; ++slotIndex )
            {
                Slot* pSlot = _listSlot.find( slotIndex );
                if ( pSlot != nullptr && pSlot->isOccupied( std::memory_order_relaxed ) )
                    fn( THandle::fromSlot( SlotHandle::make( slotIndex, pSlot->generation( std::memory_order_relaxed ) ) ), pSlot->_value );
            }
        }

        /** @brief 점유된 슬롯마다 fn(THandle, const T&) 를 부릅니다. */
        template <typename Fn>
        void forEachHandle( Fn&& fn ) const
        {
            scoped_lock<mutex> lock{ _mutex };
            for ( uint32 slotIndex = 0; slotIndex < _slotCount; ++slotIndex )
            {
                const Slot* pSlot = _listSlot.find( slotIndex );
                if ( pSlot != nullptr && pSlot->isOccupied( std::memory_order_relaxed ) )
                    fn( THandle::fromSlot( SlotHandle::make( slotIndex, pSlot->generation( std::memory_order_relaxed ) ) ), pSlot->_value );
            }
        }

        /** @brief 지금 점유된 슬롯 수를 반환합니다. */
        uint32 size() const
        {
            scoped_lock<mutex> lock{ _mutex };
            return _slotCount - static_cast<uint32>( _freeSlot.size() ) - _retiredCount - static_cast<uint32>( _listHeld.size() );
        }

        /** @brief 테이블이 비어 있는지 반환합니다. */
        bool empty() const { return size() == 0; }

        /**
         * @brief 모든 슬롯을 비웁니다. 세대는 이어 갑니다 — 비우기 전에 받은 핸들은 비운 뒤 새로 넣은 값을 가리키지 않습니다.
         * @details 주의: 슬롯 수를 0 으로 돌려 세대를 처음부터 다시 발행하면 비우기 전의 `(0, 1)` 핸들이 새 값으로 풀립니다 — 핸들이
         *          막으려던 바로 그 일입니다. 청크는 남깁니다(다시 채울 때 씁니다).
         */
        void clear()
        {
            vector<T>          listDiscarded; // 꺼낸 값은 잠금을 놓은 뒤 소멸한다(erase 와 같다)
            scoped_lock<mutex> lock{ _mutex };
            for ( uint32 slotIndex = 0; slotIndex < _slotCount; ++slotIndex )
            {
                Slot* pSlot = _listSlot.find( slotIndex );
                if ( pSlot == nullptr || pSlot->isOccupied( std::memory_order_relaxed ) == false )
                    continue;
                if constexpr ( kKeepsValueWhileHeld == false )
                    listDiscarded.push_back( std::move( pSlot->_value ) );
                freeSlot( slotIndex, *pSlot );
            }
        }

    private:
        /**
         * @brief 슬롯 하나의 값과 상태입니다.
         * @details 점유 여부와 세대는 한 원자값에 함께 둡니다. 따로 두면 락 없이 읽는 쪽이 둘을 두 번에 나눠 읽게 되고,
         *          그 사이에 지우는 쪽이 끼어들면 "점유 중 + 옛 세대" 라는 있어서는 안 되는 조합을 보게 됩니다. 이미 비워지는
         *          중인 슬롯의 값을 가리키는 포인터가 그대로 반환되는 것입니다. x86 의 메모리 모델에서는 이 틈이 거의 닫히지만
         *          arm64(맥 타깃)에서는 그렇지 않습니다. 하나로 합치면 load 한 번으로 둘 다 알 수 있고, 더 빠르기도 합니다.
         */
        using SlotState = internal::SlotState;

        struct Slot
        {
            T              _value{};
            atomic<uint32> _state{ SlotState::kFirstGeneration }; /**< `SlotState` 의 상태 값 */

            /** @brief 점유 중이고 세대가 맞으면 true 입니다(원자값을 한 번만 읽습니다). */
            bool matches( uint32 generation, std::memory_order order ) const
            {
                const uint32 state = _state.load( order );
                return SlotState::isOccupied( state ) && SlotState::getGeneration( state ) == generation;
            }

            /** @brief 현재 세대입니다(점유 여부와 관계없음). */
            uint32 generation( std::memory_order order ) const { return SlotState::getGeneration( _state.load( order ) ); }

            /** @brief 점유 중인지 반환합니다. */
            bool isOccupied( std::memory_order order ) const { return SlotState::isOccupied( _state.load( order ) ); }
        };

        /** @brief 핸들이 가리키는 점유된 슬롯을 찾습니다(뮤텍스를 잡은 상태에서 부릅니다). */
        Slot* findOccupiedSlot( SlotHandle handle ) SW_REQUIRES_LOCK( _mutex )
        {
            if ( handle.isValid() == false )
                return nullptr;
            Slot* pSlot = _listSlot.find( handle.index() );
            if ( pSlot == nullptr || pSlot->matches( handle.generation(), std::memory_order_relaxed ) == false )
                return nullptr;
            return pSlot;
        }

        /**
         * @brief 슬롯을 비우고 세대를 올린 뒤 프리 리스트에 넣습니다(뮤텍스를 잡은 상태에서 부릅니다). 지연 재사용이면 시계의 키로 세워 둡니다.
         * @details 지연 재사용에서 소멸할 것이 없는 값은 칸에 남겨, 포인터를 쥔 쪽이 끝까지 옛 값을 읽는다(`kKeepsValueWhileHeld`).
         */
        void freeSlot( uint32 index, Slot& slot ) SW_REQUIRES_LOCK( _mutex )
        {
            if constexpr ( kKeepsValueWhileHeld == false )
                slot._value = T{};
            if ( releaseSlot( slot ) == false )
                return;
            // 세대를 올린 바로 이 자리가 반납이다. 이중 반납은 `findOccupiedSlot` 의 세대 검사가 막는다
            if constexpr ( kDeferredReuse )
                _listHeld.push_back( HeldSlot{ _pReuseClock->getReuseKey(), index } );
            else
                _freeSlot.push( index );
        }

        /** @brief 키가 @p reuseWatermark 에 닿은 세워 둔 칸을 다시 내줍니다(키는 놓은 순서로 커지므로 앞에서부터 본다). */
        void reuseHeldSlots( uint64 reuseWatermark ) SW_REQUIRES_LOCK( _mutex )
        {
            size_t readyCount = 0;
            while ( readyCount < _listHeld.size() && _listHeld[readyCount]._reuseKey <= reuseWatermark )
            {
                _freeSlot.push( _listHeld[readyCount]._index );
                ++readyCount;
            }
            if ( readyCount > 0 )
                _listHeld.erase( _listHeld.begin(), _listHeld.begin() + static_cast<ptrdiff_t>( readyCount ) );
        }

        /** @brief 칸의 점유를 풀고 세대를 올립니다(뮤텍스를 잡은 상태에서 부릅니다). 세대가 한 바퀴 돌아 버린 칸이면 false 입니다. */
        bool releaseSlot( Slot& slot ) SW_REQUIRES_LOCK( _mutex )
        {
            const uint32 generation = slot.generation( std::memory_order_relaxed );
            // 점유 해제와 세대 증가를 한 번의 store 로 발행한다. 둘로 나누면 그 사이에 락 없이 읽는 쪽이
            // "점유 중 + 옛 세대" 를 보고 비워지는 중인 값의 주소를 받아 간다.
            slot._state.store( SlotState::makeReleased( generation ), std::memory_order_release );
            if ( SlotState::isRetiredOnRelease( generation ) == false )
                return true;
            ++_retiredCount; // 세대가 한 바퀴 돌았다 — 다시 쓰면 한 바퀴 전 핸들이 새 값을 가리킨다. 칸 하나를 버린다
            return false;
        }

        /** @brief 세워 둔 칸 하나와 놓을 때의 재사용 키입니다. */
        struct HeldSlot
        {
            uint64 _reuseKey{ 0 };
            uint32 _index{ 0 };
        };

    private:
        PagedArray<Slot>                               _listSlot;
        IDAllocator<uint32, IDPolicy::Reuse> _freeSlot SW_GUARDED_BY( _mutex );
        vector<HeldSlot> _listHeld                     SW_GUARDED_BY( _mutex ); ///< 지연 재사용으로 세워 둔 칸(놓은 순서). 즉시 재사용이면 늘 비어 있다
        const ReuseClock*                              _pReuseClock{ nullptr }; ///< 지연 재사용의 시계(즉시 재사용이면 nullptr)
        mutable mutex                                  _mutex;
        uint32 _slotCount                              SW_GUARDED_BY( _mutex ){ 0 }; ///< 지금까지 쓴 슬롯 수. 뮤텍스 안에서만 읽고 쓴다
        uint32 _retiredCount                           SW_GUARDED_BY( _mutex ){ 0 }; ///< 세대가 한 바퀴 돌아 은퇴시킨 슬롯 수(`SlotHandle::isLastGeneration`)
    };

    /**
     * @brief 부르는 쪽이 지키는 핸들 표입니다(`SlotTableSync::External`). 칸 재사용 · 세대 규칙은 기본 정의와 같고 잠금 · 원자값이 없습니다.
     * @details 모든 호출(읽기 포함)을 부르는 쪽의 잠금 하나 또는 스레드 하나가 직렬화해야 합니다. 칸은 `vector` 라 `insert` 가 앞서 받은 `find` 포인터를
     *          무효로 만들 수 있습니다 — 포인터는 그 잠금 구간 안에서만 씁니다. 언리얼 `TSparseArray`(잠금 없음) + 세대 핸들과 같은 자리입니다.
     */
    template <typename T, typename THandle>
    class SlotHandleTable<T, SlotTableSync::External, void, THandle>
    {
    public:
        /** @brief 값을 넣고 핸들을 반환합니다. 빈 칸이 있으면 마지막에 놓은 칸부터 다시 쓰고, 그 칸의 세대는 놓을 때 이미 올랐습니다. */
        THandle insert( T value )
        {
            const uint32 index = _freeSlot.reserve( _listSlot );
            if ( index == _listSlot.size() )
                _listSlot.push_back( Slot{} );
            Slot& slot  = _listSlot[index];
            slot._value = std::move( value );
            slot._state = SlotState::makeOccupied( slot.generation() );
            return THandle::fromSlot( SlotHandle::make( index, slot.generation() ) );
        }

        /** @brief 핸들이 점유된 칸의 지금 세대를 가리키면 값 포인터를, 아니면 nullptr 을 반환합니다. */
        T* find( THandle handle ) { return const_cast<T*>( static_cast<const SlotHandleTable*>( this )->find( handle ) ); }

        /** @brief 핸들이 점유된 칸의 지금 세대를 가리키면 값 포인터를, 아니면 nullptr 을 반환합니다. */
        const T* find( THandle handle ) const
        {
            const Slot* pSlot = findOccupiedSlot( handle.getSlot() );
            return pSlot != nullptr ? std::addressof( pSlot->_value ) : nullptr;
        }

        /** @brief 칸을 비우고 세대를 올린 뒤, 꺼낸 값을 outValue 에 담습니다. 핸들이 무효면 false 입니다. */
        [[nodiscard]] bool take( THandle handle, T& outValue )
        {
            const SlotHandle slot  = handle.getSlot();
            Slot* const      pSlot = const_cast<Slot*>( findOccupiedSlot( slot ) );
            if ( pSlot == nullptr )
                return false;
            outValue = std::move( pSlot->_value );
            freeSlot( slot.index(), *pSlot );
            return true;
        }

        /** @brief 핸들이 가리키는 칸을 비워 핸들을 무효로 만듭니다. 핸들이 유효했으면 true 이고, 이미 무효면 할 일이 없습니다(이중 반납은 세대 검사가 막는다). */
        bool erase( THandle handle )
        {
            const SlotHandle slot  = handle.getSlot();
            Slot* const      pSlot = const_cast<Slot*>( findOccupiedSlot( slot ) );
            if ( pSlot == nullptr )
                return false;
            freeSlot( slot.index(), *pSlot );
            return true;
        }

        /** @brief 점유된 칸마다 fn(T&) 를 칸 번호 순으로 부릅니다. 도는 동안 표를 고치지 않습니다. */
        template <typename Fn>
        void forEach( Fn&& fn )
        {
            for ( Slot& slot : _listSlot )
            {
                if ( slot.isOccupied() )
                    fn( slot._value );
            }
        }

        /** @brief 점유된 칸마다 fn(THandle, T&) 를 칸 번호 순으로 부릅니다. 도는 동안 표를 고치지 않습니다. */
        template <typename Fn>
        void forEachHandle( Fn&& fn )
        {
            for ( uint32 slotIndex = 0; slotIndex < static_cast<uint32>( _listSlot.size() ); ++slotIndex )
            {
                Slot& slot = _listSlot[slotIndex];
                if ( slot.isOccupied() )
                    fn( THandle::fromSlot( SlotHandle::make( slotIndex, slot.generation() ) ), slot._value );
            }
        }

        /** @brief 점유된 칸마다 fn(THandle, const T&) 를 칸 번호 순으로 부릅니다. */
        template <typename Fn>
        void forEachHandle( Fn&& fn ) const
        {
            for ( uint32 slotIndex = 0; slotIndex < static_cast<uint32>( _listSlot.size() ); ++slotIndex )
            {
                const Slot& slot = _listSlot[slotIndex];
                if ( slot.isOccupied() )
                    fn( THandle::fromSlot( SlotHandle::make( slotIndex, slot.generation() ) ), slot._value );
            }
        }

        /** @brief 지금 점유된 칸 수를 반환합니다. */
        uint32 size() const { return static_cast<uint32>( _listSlot.size() - _freeSlot.size() ) - _retiredCount; }

        /** @brief 표가 비어 있는지 반환합니다. */
        bool empty() const { return size() == 0; }

        /** @brief 모든 칸을 비웁니다. 세대는 이어 갑니다 — 비우기 전에 받은 핸들은 비운 뒤 새로 넣은 값을 가리키지 않습니다(기본 정의의 `clear` 와 같다). */
        void clear()
        {
            for ( uint32 slotIndex = 0; slotIndex < static_cast<uint32>( _listSlot.size() ); ++slotIndex )
            {
                if ( _listSlot[slotIndex].isOccupied() )
                    freeSlot( slotIndex, _listSlot[slotIndex] );
            }
        }

    private:
        using SlotState = internal::SlotState;

        /** @brief 칸 하나의 값과 상태입니다. 상태 값은 기본 정의와 같은 `SlotState` 규칙이라 두 정책의 세대 규칙이 같습니다. */
        struct Slot
        {
            T      _value{};
            uint32 _state{ SlotState::kFirstGeneration }; /**< `SlotState` 의 상태 값 */

            uint32 generation() const { return SlotState::getGeneration( _state ); }
            bool   isOccupied() const { return SlotState::isOccupied( _state ); }
        };

        /** @brief 핸들이 가리키는 점유된 칸입니다. 없으면 nullptr 입니다. */
        const Slot* findOccupiedSlot( SlotHandle handle ) const
        {
            if ( handle.isValid() == false || handle.index() >= _listSlot.size() )
                return nullptr;
            const Slot& slot = _listSlot[handle.index()];
            return slot.isOccupied() && slot.generation() == handle.generation() ? &slot : nullptr;
        }

        /** @brief 칸을 비우고 세대를 올린 뒤 빈 칸 스택에 넣습니다. */
        void freeSlot( uint32 index, Slot& slot )
        {
            slot._value             = T{};
            const uint32 generation = slot.generation();
            slot._state             = SlotState::makeReleased( generation );
            if ( SlotState::isRetiredOnRelease( generation ) )
            {
                ++_retiredCount; // 기본 정의의 `freeSlot` 과 같다 — 한 바퀴 돈 칸은 다시 쓰지 않는다
                return;
            }
            _freeSlot.push( index );
        }

    private:
        vector<Slot>                         _listSlot;          ///< 칸(번호 = 핸들의 index)
        IDAllocator<uint32, IDPolicy::Reuse> _freeSlot;          ///< 놓은 칸 번호(마지막에 놓은 것부터 다시 쓴다)
        uint32                               _retiredCount{ 0 }; ///< 세대가 한 바퀴 돌아 은퇴시킨 칸 수
    };

    /**
     * @brief 표가 칸 번호를 내지 않고 바깥이 정한 키(영속 id)로 칸을 고르는 표의 핸들 자리입니다(아래 특수화의 표지).
     * @details @p TKeyPolicy 는 `static constexpr uint32 kChunkSize` · `kMaxChunk`(곱이 칸 수이고 2 의 거듭제곱)와
     *          `static uint64 getKey( const T& value )`(값이 가진 키)를 가진다.
     */
    template <typename TKeyPolicy>
    struct SlotKeyedBy
    {
    };

    /**
     * @brief 바깥이 정한 키로 칸을 고르는 포인터 표입니다. 칸은 키의 아래 비트(`getSlotIndex`)이고, 칸을 다른 살아 있는 값이 쓰고 있을 때만 넘침 맵에 둡니다.
     * @details 키가 세이브 · 씬 이동 · 편집 → 플레이 복사를 넘어 같아야 해서 표가 칸 번호를 내는 기본 정의를 쓸 수 없는 자리다(게임 오브젝트 id).
     *          칸 번호를 따로 내면 키 → 칸 맵이 하나 더 들어 찾기가 해시가 된다. 언리얼 `FUObjectArray` 는 칸을 재사용하고 약한 포인터가 일련번호를 견주는데, 여기서는 키가 일련번호다.
     *
     *          잠금: 고치기(`insert` · `erase` · `clear`)와 넘침까지 보는 찾기(`find`)는 부르는 쪽 잠금 아래에서 부른다(`External`).
     *          칸만 보는 찾기(`findInSlot`)와 넘침 수(`getOverflowCount`)는 잠금 없이 어느 스레드에서나 부른다. 칸은 원자 포인터 하나(8 바이트)이고,
     *          칸 배열은 늘어나도 주소가 옮겨지지 않는 청크(`PagedArray`)라 읽는 쪽과 부딪히지 않는다. 청크는 `kMaxChunk` 개를 넘지 않는다.
     *
     *          키를 그대로 칸 번호로 쓰지 않는 까닭: 칸 수를 넘는 키가 모두 넘침 맵(잠금과 해시)으로 가서, 스폰이 잦은 게임은 몇 시간 뒤 모든 찾기가 그 길을 탄다.
     *          아래 비트로 고르면 칸 수만큼 떨어진 키 둘이 함께 살아 있을 때만 나중 것이 맵으로 간다(보통 비어 있다).
     *          칸의 값이 다른 키를 가질 수 있으므로 찾기가 값의 키를 견준다. 다만 칸 수를 넘는 키가 한 번도 들어오지 않았으면 칸 번호가 곧 키라 견주지 않는다
     *          (늘 견주면 값의 키를 한 번 더 읽어 Release 찾기가 5.6 ns 에서 6.4 ns 로 느려졌다).
     */
    template <typename T, typename TKeyPolicy>
    class SlotHandleTable<T*, SlotTableSync::External, void, SlotKeyedBy<TKeyPolicy>>
    {
    public:
        /** @brief 칸 수입니다. 이만큼 떨어진 키 둘이 함께 살아 있을 때만 나중 것이 넘침 맵으로 갑니다. */
        static constexpr uint64 kSlotCount = static_cast<uint64>( TKeyPolicy::kChunkSize ) * TKeyPolicy::kMaxChunk;
        static_assert( kSlotCount != 0 && ( kSlotCount & ( kSlotCount - 1 ) ) == 0, "SlotKeyedBy needs a power-of-two slot count" );

        /** @brief 키 @p key 의 칸 번호입니다. */
        static constexpr uint64 getSlotIndex( uint64 key ) { return key & ( kSlotCount - 1 ); }

        SlotHandleTable()                                    = default;
        SlotHandleTable( const SlotHandleTable& )            = delete;
        SlotHandleTable& operator=( const SlotHandleTable& ) = delete;

        /** @brief @p pValue 를 키 @p key 로 넣습니다. 칸이 비었거나 같은 값이면 칸에, 다른 값이 쓰고 있으면 넘침 맵에 넣습니다. 부르는 쪽 잠금 아래에서 부릅니다. */
        void insert( uint64 key, T* pValue )
        {
            atomic<T*>* pSlot         = _listSlot.getOrCreate( getSlotIndex( key ) );
            const T*    pOccupant     = pSlot != nullptr ? pSlot->load( std::memory_order_relaxed ) : nullptr;
            const bool  bTakenByOther = pOccupant != nullptr && pOccupant != pValue;
            if ( pSlot == nullptr || bTakenByOther )
            {
                _mapOverflow.insert_or_assign( key, pValue );
                _overflowCount.store( static_cast<uint32>( _mapOverflow.size() ), std::memory_order_release );
                return;
            }
            // 칸을 발행하기 전에 적는다. 읽는 쪽은 칸을 acquire 로 읽은 뒤 이것을 보므로, 감긴 키의 값을 보는 쪽은 반드시 0 을 본다.
            if ( key >= kSlotCount )
                _compareFromKey.store( 0, std::memory_order_relaxed );
            pSlot->store( pValue, std::memory_order_release );
        }

        /** @brief 키 @p key 의 @p pValue 를 뺍니다. 칸에 있으면 칸을 비우고, 아니면 넘침 맵에서 뺍니다. 부르는 쪽 잠금 아래에서 부릅니다. */
        void erase( uint64 key, const T* pValue )
        {
            atomic<T*>* pSlot = _listSlot.find( getSlotIndex( key ) ); // 빼는 길이라 청크를 새로 만들지 않는다
            if ( pSlot != nullptr && pSlot->load( std::memory_order_relaxed ) == pValue )
            {
                pSlot->store( nullptr, std::memory_order_release );
                return;
            }
            _mapOverflow.erase( key );
            _overflowCount.store( static_cast<uint32>( _mapOverflow.size() ), std::memory_order_release );
        }

        /** @brief 칸이 키 @p key 의 값을 들고 있으면 반환합니다. 잠금 없이 어느 스레드에서나 부릅니다. 비었거나 다른 키의 값이면 nullptr 입니다(넘침 맵은 보지 않는다). */
        T* findInSlot( uint64 key ) const
        {
            const atomic<T*>* pSlot = _listSlot.find( getSlotIndex( key ) );
            if ( pSlot == nullptr )
                return nullptr;
            T* pValue = pSlot->load( std::memory_order_acquire );
            if ( pValue == nullptr )
                return nullptr;
            // 묻는 키가 감긴 것이거나 감긴 키가 들어온 적이 있을 때(`_compareFromKey` 가 0)만 값의 키를 견준다.
            if ( key >= _compareFromKey.load( std::memory_order_relaxed ) && TKeyPolicy::getKey( *pValue ) != key )
                return nullptr;
            return pValue;
        }

        /** @brief 키 @p key 의 값을 칸과 넘침 맵에서 찾습니다. 없으면 nullptr 입니다. 부르는 쪽 잠금 아래에서 부릅니다. */
        T* find( uint64 key ) const
        {
            T* pValue = findInSlot( key );
            if ( pValue != nullptr )
                return pValue;
            const auto it = _mapOverflow.find( key );
            return it != _mapOverflow.end() ? it->second : nullptr;
        }

        /** @brief 넘침 맵에 든 값 수입니다. 잠금 없이 읽습니다. 0 이면 칸에서 못 찾은 키를 넘침 맵에서 찾지 않아도 됩니다(잠금을 잡지 않는다). */
        uint32 getOverflowCount() const { return _overflowCount.load( std::memory_order_acquire ); }

        /** @brief 모든 칸과 넘침 맵을 비웁니다. 잠금 없이 읽는 쪽이 있을 수 있어 청크는 남깁니다. 부르는 쪽 잠금 아래에서 부릅니다. */
        void clear()
        {
            _mapOverflow.clear();
            _overflowCount.store( 0, std::memory_order_release );
            _listSlot.forEachElement( []( atomic<T*>& slot )
            { slot.store( nullptr, std::memory_order_release ); } );
            _compareFromKey.store( kSlotCount, std::memory_order_relaxed );
        }

    private:
        PagedArray<atomic<T*>, PagedArrayIndexed<TKeyPolicy::kChunkSize, TKeyPolicy::kMaxChunk>> _listSlot;
        atomic<uint64>                                                                           _compareFromKey{ kSlotCount }; ///< 이 값 이상의 키를 물으면 값의 키와 견준다. 칸 수를 넘은 키가 들어오면 0 이 되고 `clear` 가 되돌린다
        unordered_map<uint64, T*>                                                                _mapOverflow;                  ///< 칸을 다른 살아 있는 값이 쓰는 키만 둔다(보통 비어 있다). 모든 값을 넣지 않는다 — 스폰마다 노드 할당이 붙는다
        atomic<uint32>                                                                           _overflowCount{ 0 };           ///< `_mapOverflow` 의 크기다
    };
} // namespace sw
