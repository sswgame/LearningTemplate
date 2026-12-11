/**
 * @file SlotHandle.h
 * @brief index · generation 으로 이루어진 불투명 핸들입니다. generation 0 은 무효입니다.
 * @note `SlotHandleTable` 의 슬롯을 가리키는 범용 핸들입니다. RHI 리소스 · 물리 바디 · 공간 분할 키가 이것을 씁니다.
 *       게임 오브젝트와는 관계가 없습니다(게임 오브젝트 참조는 `GameObjectHandle`).
 */
#pragma once
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /**
     * @brief 슬롯 인덱스와 세대를 묶은 핸들입니다.
     * @details 파괴된 뒤 인덱스가 재사용돼도, 옛 핸들은 세대가 달라 무효입니다.
     *          packed 배치는 (generation << 32) | index 이며, 값 0 은 무효입니다.
     */
    class SlotHandle
    {
    public:
        /** @brief 세대 칸 전부(32비트)입니다 — 상태 비트를 따로 담지 않는 쪽의 `nextGeneration` 기본 마스크. */
        static constexpr uint32 kAllGenerationBits = 0xFFFF'FFFFu;

        /** @brief 무효 핸들(index 0, generation 0)을 만듭니다. */
        constexpr SlotHandle() noexcept = default;

        /** @brief 인덱스와 세대로 핸들을 만듭니다. generation 0 은 무효입니다. */
        static constexpr SlotHandle make( uint32 index, uint32 generation ) noexcept
        {
            SlotHandle handle;
            handle._index      = index;
            handle._generation = generation;
            return handle;
        }

        /**
         * @brief 칸을 놓을 때 올릴 다음 세대입니다 — @p generation + 1 을 @p mask 로 자르고, 한 바퀴 돌아 0(무효 핸들 몫)이 되면 1 로 건너뜁니다.
         * @details 핸들 표 두 벌(`SlotHandleTable` 의 잠금 정책 둘)이 같은 규칙을 쓴다. 상태 비트를 세대와 한 값에 담는 표는 세대 칸만 남긴 @p mask 를 넘긴다.
         */
        static constexpr uint32 nextGeneration( uint32 generation, uint32 mask = kAllGenerationBits ) noexcept
        {
            const uint32 next = ( generation + 1u ) & mask;
            return next != 0 ? next : 1u;
        }

        /**
         * @brief @p generation 이 @p mask 안의 마지막 세대라 다음 세대가 처음(1)으로 돌아가면 true 입니다.
         * @details 돌아간 칸을 다시 쓰면 한 바퀴 전의 옛 핸들이 새 값을 가리킨다(ABA). 핸들 표는 이런 칸을 빈 칸 목록에 돌려놓지 않고 은퇴시킨다 —
         *          빈 칸은 마지막에 놓은 것부터 다시 쓰므로(LIFO) 한 칸에 재사용이 몰려 31 비트 세대도 빠른 반복이면 몇십 분 만에 돈다.
         */
        static constexpr bool isLastGeneration( uint32 generation, uint32 mask = kAllGenerationBits ) noexcept { return ( ( generation + 1u ) & mask ) == 0; }

        /** @brief packed uint64 에서 핸들을 복원합니다. */
        static constexpr SlotHandle fromPacked( uint64 packed ) noexcept { return make( static_cast<uint32>( packed ), static_cast<uint32>( packed >> 32 ) ); }

        /**
         * @brief 칸 핸들에서 핸들을 만듭니다. `getSlot` 과 함께 `SlotHandleTable` 의 핸들 형식(@p THandle) 계약입니다.
         * @details 종류별 핸들(`RHIHandle` · `PhysicsHandle`)도 같은 두 함수를 가져, 버퍼 표에 텍스처 핸들을 넘기면 컴파일이 멈춘다.
         */
        static constexpr SlotHandle fromSlot( SlotHandle slot ) noexcept { return slot; }
        /** @brief 칸 핸들입니다(이 형식은 자기 자신). */
        [[nodiscard]] constexpr SlotHandle getSlot() const noexcept { return *this; }

        /** @brief 슬롯 인덱스를 반환합니다. */
        [[nodiscard]] constexpr uint32 index() const noexcept { return _index; }
        /** @brief 세대를 반환합니다. 0 이면 무효입니다. */
        [[nodiscard]] constexpr uint32 generation() const noexcept { return _generation; }
        /** @brief (generation << 32) | index 를 반환합니다. */
        [[nodiscard]] constexpr uint64 packed() const noexcept { return ( static_cast<uint64>( _generation ) << 32 ) | static_cast<uint64>( _index ); }
        /** @brief 해시 컨테이너 키 값(`DefaultHash`)입니다. 버킷 섞기는 표가 하므로 packed 그대로 둔다 — 구현마다 다른 `std::hash<uint64>` 에 기대지 않는다. */
        [[nodiscard]] constexpr uint64 computeHash() const noexcept { return packed(); }

        /** @brief generation 이 0 이 아니면 true 입니다. 테이블에서 아직 점유 중인지는 따로 확인해야 합니다. */
        [[nodiscard]] constexpr bool isValid() const noexcept { return _generation != 0; }
        /** @brief isValid() 와 같습니다. */
        [[nodiscard]] constexpr explicit operator bool() const noexcept { return isValid(); }

        friend constexpr bool operator==( SlotHandle lhs, SlotHandle rhs ) noexcept { return lhs._index == rhs._index && lhs._generation == rhs._generation; }
        friend constexpr bool operator!=( SlotHandle lhs, SlotHandle rhs ) noexcept { return ( lhs == rhs ) == false; }
        friend constexpr bool operator<( SlotHandle lhs, SlotHandle rhs ) noexcept { return lhs.packed() < rhs.packed(); }

        /**
         * @brief 상태 코덱입니다. packed uint64 하나를 놓는다. 시뮬레이션이 스스로 내주는 번호(RTS 유닛 `RTSUnitID`)를 상태 칸으로 싣는 데 쓴다.
         * @details Core 는 StateIO 아래 층이라 형식 인자로 받는다(`StateIO::findStateValue` 가 `serializeState` 로 찾는다 — `IDAllocator` 와 같다). 값은 검사하지 않는다(무효 핸들도 상태다).
         *          표가 런타임에 내주는 핸들(RHI · 물리 · 전송)은 실행마다 달라 상태에 싣지 않는다 — 그런 칸은 PROPERTY( RuntimeState ) 로 두지 않는다.
         */
        template <typename TStateIO>
        void serializeState( TStateIO& io )
        {
            uint64 packedValue = packed();
            io.value( packedValue );
            if ( io.isReading() )
                *this = fromPacked( packedValue );
        }

        /// 스트림 타입을 템플릿으로 받아 <ostream> 없이 선언한다(쓰는 쪽이 스트림 헤더를 include 한다).
        template <typename Stream, typename = decltype( std::declval<Stream&>() << uint32{} )>
        friend Stream& operator<<( Stream& os, SlotHandle handle )
        {
            os << handle._index << ':' << handle._generation;
            return os;
        }

    private:
        uint32 _index{ 0 };
        uint32 _generation{ 0 };
    };
} // namespace sw
