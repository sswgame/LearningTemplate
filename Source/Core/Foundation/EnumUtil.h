/**
 * @file EnumUtil.h
 * @brief 비트플래그 enum 을 검사하고 조합하는 도우미입니다. 전부 static · constexpr 이고 리플렉션(TypeRegistry)을 조회하지 않습니다.
 *
 * @note 이 파일이 쓰는 것은 `<type_traits>` 의 넷(`is_enum_v` · `underlying_type_t` · `enable_if_t` · `false_type`)뿐입니다.
 *       `StdHeaders.h` 를 include 하지 말 것 — 비트플래그 연산자를 쓰려는 쪽이 `<regex>` 같은 무거운 헤더까지 끌어옵니다.
 */
#pragma once
#include "Core/Foundation/BitFlagTrait.h"
#include "Core/Foundation/Macros.h"

#include <type_traits>

namespace sw
{

    // ------------------------------------------------------------------------------
    // 1) EnumUtil — 비트플래그 enum 검사/조합 (전부 static, constexpr)
    // ------------------------------------------------------------------------------
    /**
     * @struct EnumUtil
     * @brief 비트플래그로 쓰는 enum class 를 다루는 컴파일 타임 도우미입니다.
     * @details `TypeRegistry::hasFlag<E>()` 와 달리 리플렉션 레지스트리를 조회하지 않아 자주 도는 경로에서도 부담이 없습니다.
     *          기반 정수 타입의 비트 연산만 하고 전부 constexpr 이라 컴파일 타임에 계산될 수 있습니다. ENUM(Flags) 로
     *          선언했는지와 관계없이 아무 enum class 에나 쓸 수 있습니다.
     */
    struct EnumUtil
    {
        /** @brief `contains` 의 비트가 `flags` 에 모두 켜져 있으면 true 입니다. */
        template <typename E>
        static constexpr bool hasFlag( E flags, E contains ) noexcept
        {
            static_assert( std::is_enum_v<E>, "EnumUtil::hasFlag requires an enum type" );
            using Underlying = std::underlying_type_t<E>;
            return ( static_cast<Underlying>( flags ) & static_cast<Underlying>( contains ) ) == static_cast<Underlying>( contains );
        }

        /** @brief `mask` 의 비트 중 하나라도 `flags` 에 켜져 있으면 true 입니다. */
        template <typename E>
        static constexpr bool hasAnyFlag( E flags, E mask ) noexcept
        {
            static_assert( std::is_enum_v<E>, "EnumUtil::hasAnyFlag requires an enum type" );
            using Underlying = std::underlying_type_t<E>;
            return ( static_cast<Underlying>( flags ) & static_cast<Underlying>( mask ) ) != Underlying{ 0 };
        }

        /** @brief `flag` 비트를 켠 값을 반환합니다(`flags | flag` 와 같습니다). */
        template <typename E>
        static constexpr E setFlag( E flags, E flag ) noexcept
        {
            static_assert( std::is_enum_v<E>, "EnumUtil::setFlag requires an enum type" );
            using Underlying = std::underlying_type_t<E>;
            return static_cast<E>( static_cast<Underlying>( flags ) | static_cast<Underlying>( flag ) );
        }

        /** @brief `flag` 비트를 끈 값을 반환합니다(`flags & ~flag` 와 같습니다). */
        template <typename E>
        static constexpr E clearFlag( E flags, E flag ) noexcept
        {
            static_assert( std::is_enum_v<E>, "EnumUtil::clearFlag requires an enum type" );
            using Underlying = std::underlying_type_t<E>;
            return static_cast<E>( static_cast<Underlying>( flags ) & static_cast<Underlying>( ~static_cast<Underlying>( flag ) ) );
        }

        /**
         * @brief 차례 열거자 @p value 의 자리에 비트 하나를 켠 @p TMask 입니다(`1 << value`). 자리가 @p TMask 의 폭을 넘으면 0 입니다.
         * @details 열거자 집합을 정수 마스크로 드는 형식(`LightKindTable` · `RHIBufferKindSet` 등)이 식을 저마다 적지 않게 한 곳에 둔다. 부호 있는 마스크는 받지 않는다(부호 비트 시프트는 UB).
         */
        template <typename TMask, typename E>
        static constexpr TMask bit( E value ) noexcept
        {
            static_assert( std::is_enum_v<E>, "EnumUtil::bit requires an enum type" );
            static_assert( std::is_unsigned_v<TMask>, "EnumUtil::bit makes unsigned masks only" );
            const uint64 index = static_cast<uint64>( value );
            return index < sizeof( TMask ) * 8 ? static_cast<TMask>( uint64{ 1 } << index ) : TMask{ 0 };
        }
    };
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // 2) 비트플래그 연산자 — sw::IsBitFlagEnum<E>로 opt-in 된 타입에만 적용
    // ------------------------------------------------------------------------------
    /**
     * @details 연산자를 `namespace sw` 안에 정의하고 전역에는 using 으로 다시 내놓는 이유는 이름 조회 규칙 때문입니다.
     *          한정하지 않은 연산자 호출은 (a) 호출한 자리에서 바깥쪽 스코프로 훑어 나가는 일반 조회와 (b) 인자 타입이 속한
     *          네임스페이스를 보는 ADL 을 함께 씁니다.
     *          - 전역에만 두면: `Engine/Graphics/RHI/RHIFormat.h` 가 이미 `sw::operator|(RHIBufferUsage, ...)` 를 갖고 있어서,
     *            `sw::editor::PanelFlags` 처럼 sw 안쪽에 있는 enum 은 (a) 가 sw 에서 그 이름을 찾는 순간 멈춥니다. C++ 조회는
     *            같은 이름을 찾으면 후보가 맞지 않아도 더 바깥(전역)으로 가지 않으므로 전역 연산자를 끝내 보지 못합니다.
     *          - sw 안에만 두면: 네임스페이스 없이 전역에 선언한 enum(TestFlag 등)은 (a) 도 (b) 도 sw 를 보지 않아 찾지 못합니다.
     *          그래서 정의는 여기 한 번만 두고 전역에는 아래에서 using 선언으로 끌어와, 로직을 겹치지 않고 두 경우를 모두
     *          덮습니다. `IsBitFlagEnum<E>` 로 opt-in 하지 않은 타입은 SFINAE 로 후보에서 빠지므로 `RHIBufferUsage` 같은 다른
     *          `operator|` 와 함께 있어도 부딪히지 않습니다.
     */
    template <typename E, typename = std::enable_if_t<IsBitFlagEnum<E>::value>>
    SW_INLINE constexpr E operator|( E lhs, E rhs ) noexcept
    {
        return EnumUtil::setFlag( lhs, rhs );
    }

    template <typename E, typename = std::enable_if_t<IsBitFlagEnum<E>::value>>
    SW_INLINE constexpr E operator&( E lhs, E rhs ) noexcept
    {
        using Underlying = std::underlying_type_t<E>;
        return static_cast<E>( static_cast<Underlying>( lhs ) & static_cast<Underlying>( rhs ) );
    }

    template <typename E, typename = std::enable_if_t<IsBitFlagEnum<E>::value>>
    SW_INLINE constexpr E operator^( E lhs, E rhs ) noexcept
    {
        using Underlying = std::underlying_type_t<E>;
        return static_cast<E>( static_cast<Underlying>( lhs ) ^ static_cast<Underlying>( rhs ) );
    }

    template <typename E, typename = std::enable_if_t<IsBitFlagEnum<E>::value>>
    SW_INLINE constexpr E operator~( E val ) noexcept
    {
        using Underlying = std::underlying_type_t<E>;
        return static_cast<E>( ~static_cast<Underlying>( val ) );
    }

    template <typename E, typename = std::enable_if_t<IsBitFlagEnum<E>::value>>
    SW_INLINE constexpr E& operator|=( E& lhs, E rhs ) noexcept
    {
        return lhs = lhs | rhs;
    }

    template <typename E, typename = std::enable_if_t<IsBitFlagEnum<E>::value>>
    SW_INLINE constexpr E& operator&=( E& lhs, E rhs ) noexcept
    {
        return lhs = lhs & rhs;
    }

    template <typename E, typename = std::enable_if_t<IsBitFlagEnum<E>::value>>
    SW_INLINE constexpr E& operator^=( E& lhs, E rhs ) noexcept
    {
        return lhs = lhs ^ rhs;
    }

} // namespace sw

// ------------------------------------------------------------------------------
// 3) 전역 스코프로 다시 내놓기 — 네임스페이스 없이 선언한 enum(예: 전역 TestFlag)용
// ------------------------------------------------------------------------------
/** @brief 위 sw:: 연산자를 그대로 끌어옵니다. 로직은 여기 없고 전부 sw:: 쪽에만 있습니다. */
using sw::operator|;
using sw::operator&;
using sw::operator^;
using sw::operator~;
using sw::operator|=;
using sw::operator&=;
using sw::operator^=;
