/**
 * @file RTSUnitID.h
 * @brief RTS 유닛 id 입니다. 시뮬레이션이 내주는 슬롯 번호 · 세대라 상태(롤백 · 세이브)에 싣는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/SlotHandle.h"

namespace sw
{
    /**
     * @class RTSUnitID
     * @brief 유닛 id 입니다. 죽은 유닛의 슬롯이 다시 쓰여도 세대가 달라서 옛 id 로는 찾을 수 없습니다.
     * @details `SlotHandle` 과 서로 바뀌지 않는 종류별 형식이다. SlotHandle 은 런타임 표(RHI · 물리 · 전송)가 내주는 핸들이라 상태 코덱이 없고,
     *          내장 표 줄(역할 None)이라 `PROPERTY( RuntimeState )` 칸이 될 수 없다. 유닛 id 는 시뮬레이션이 결정적으로 내주므로 상태 코덱을 가진다.
     *          내장 표 밖의 값 형식이라 생성 코드가 상태 칸에 이 코덱을 묶는다(`StateIO::findStateValue`).
     *          언리얼 Mass 도 엔티티 번호 · 세대를 따로 된 형식(`FMassEntityHandle`)으로 든다.
     */
    class RTSUnitID
    {
    public:
        /** @brief 무효 id 입니다. */
        constexpr RTSUnitID() noexcept = default;

        static constexpr RTSUnitID make( uint32 index, uint32 generation ) noexcept
        {
            RTSUnitID unitID;
            unitID._slot = SlotHandle::make( index, generation );
            return unitID;
        }

        /** @brief 유닛 목록의 슬롯 번호입니다. */
        [[nodiscard]] constexpr uint32 index() const noexcept { return _slot.index(); }
        /** @brief 세대입니다. 0 이면 무효입니다. */
        [[nodiscard]] constexpr uint32   generation() const noexcept { return _slot.generation(); }
        [[nodiscard]] constexpr uint64   computeHash() const noexcept { return _slot.computeHash(); }
        [[nodiscard]] constexpr bool     isValid() const noexcept { return _slot.isValid(); }
        [[nodiscard]] constexpr explicit operator bool() const noexcept { return _slot.isValid(); }

        friend constexpr bool operator==( RTSUnitID lhs, RTSUnitID rhs ) noexcept { return lhs._slot == rhs._slot; }
        friend constexpr bool operator!=( RTSUnitID lhs, RTSUnitID rhs ) noexcept { return lhs._slot != rhs._slot; }
        friend constexpr bool operator<( RTSUnitID lhs, RTSUnitID rhs ) noexcept { return lhs._slot < rhs._slot; }

        /**
         * @brief 상태 코덱입니다. packed uint64 하나를 놓는다. 값은 검사하지 않는다(무효 id 도 상태다). 살아 있는 유닛인지는 읽은 쪽이 월드에서 찾아 본다.
         * @details 형식 인자로 받아 이 헤더가 `StateIO.h` 를 끌지 않게 한다(`IDAllocator` 와 같다).
         */
        template <typename TStateIO>
        void serializeState( TStateIO& io )
        {
            uint64 packedValue = getPacked();
            io.value( packedValue );
            if ( io.isReading() )
                *this = fromPacked( packedValue );
        }

    private:
        friend struct RTSUnitIDTestAccess; ///< 테스트만 비공개 멤버를 본다

        static constexpr RTSUnitID fromPacked( uint64 packed ) noexcept
        {
            RTSUnitID unitID;
            unitID._slot = SlotHandle::fromPacked( packed );
            return unitID;
        }

        /** @brief (generation << 32) | index 입니다. 명령 · 상태 바이트가 이 값 하나를 싣는다. */
        [[nodiscard]] constexpr uint64 getPacked() const noexcept { return _slot.getPacked(); }

    private:
        SlotHandle _slot{};
    };
} // namespace sw
