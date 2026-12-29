/**
 * @file EnumUtil.h
 * @brief 비트플래그 enum 을 검사하고 조합하는 도우미와, `ENUM( Flags )` 로 opt-in 한 열거형에만 열리는 비트 연산자입니다.
 *        전부 constexpr 이고 리플렉션(TypeRegistry)을 조회하지 않습니다.
 *
 * @note ReflectionParser 가 만드는 `FlagOps.gen.h` 가 이 파일을 include 하고 열거형마다 `EnumUtil::IsBitFlagEnum` 특수화 한 줄을 둡니다. 그 파일은 타깃의 모든 TU 에 강제 include(`/FI`) 되므로, 여기서 include 한 이름은 모든 TU 에 이미 있는 이름이 되어
 *       다른 헤더의 include 누락을 가립니다. 그래서 `<type_traits>` 와 `SW_API` 를 주는 `Macros.h` 밖에는 include 하지 않습니다.
 */
#pragma once

#include "Core/Base/Macros.h"

#include <type_traits>

namespace sw
{
    // ------------------------------------------------------------------------------
    // 1) EnumUtil — 비트플래그 enum 검사/조합 (전부 static, constexpr)
    // ------------------------------------------------------------------------------
    /**
     * @struct EnumUtil
     * @brief 비트플래그로 쓰는 enum class 를 다루는 컴파일 타임 도우미입니다.
     * @details 리플렉션 레지스트리를 조회하지 않아 자주 도는 경로에서도 부담이 없습니다.
     *          기반 정수 타입의 비트 연산만 하고 전부 constexpr 이라 컴파일 타임에 계산될 수 있습니다. ENUM(Flags) 로
     *          선언했는지와 관계없이 아무 enum class 에나 쓸 수 있습니다.
     */
    struct SW_API EnumUtil
    {
        /**
         * @brief ENUM(Flags) 로 선언한 타입만 true 로 특수화됩니다(ReflectionParser 가 enum 하나마다 한 줄씩 생성합니다).
         * @details 아래 |, &, ^, ~, |=, &=, ^= 연산자는 이 트레이트가 true 인 타입에만 열려 있습니다. 그래서 opt-in 하지 않은
         *          enum class 에는 적용되지 않고, `Color::Red | Color::Green` 같은 뜻 없는 조합은 여전히 컴파일 오류입니다.
         */
        template <typename E>
        struct IsBitFlagEnum : std::false_type
        {
        };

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
         * @details 열거자 집합을 정수 마스크로 드는 형식(`LightTypeTable` · `RHIBufferTypeSet` 등)이 식을 저마다 적지 않게 한 곳에 둔다. 부호 있는 마스크는 받지 않는다(부호 비트 시프트는 UB).
         */
        template <typename TMask, typename E>
        static constexpr TMask bit( E value ) noexcept
        {
            static_assert( std::is_enum_v<E>, "EnumUtil::bit requires an enum type" );
            static_assert( std::is_unsigned_v<TMask>, "EnumUtil::bit makes unsigned masks only" );
            using Index       = std::make_unsigned_t<std::underlying_type_t<E>>; // 음수 열거자는 큰 수가 되어 아래에서 0 이 된다
            const Index index = static_cast<Index>( value );
            return index < sizeof( TMask ) * 8 ? static_cast<TMask>( 1ULL << index ) : TMask{ 0 };
        }
    };

    // ------------------------------------------------------------------------------
    // 2) 비트플래그 연산자 — sw::EnumUtil::IsBitFlagEnum<E>로 opt-in 된 타입에만 적용
    // ------------------------------------------------------------------------------
    /**
     * @details 연산자를 `namespace sw` 안에 정의하고 전역에는 using 으로 다시 내놓는 이유는 이름 조회 규칙 때문입니다.
     *          한정하지 않은 연산자 호출은 (a) 호출한 자리에서 바깥쪽 스코프로 훑어 나가는 일반 조회와 (b) 인자 타입이 속한
     *          네임스페이스를 보는 ADL 을 함께 씁니다.
     *          - 전역에만 두면: `Engine/Rendering/Graphics/Core/RHIFormat.h` 가 이미 `sw::operator|(RHIBufferUsage, ...)` 를 갖고 있어서,
     *            `sw::editor::PanelFlags` 처럼 sw 안쪽에 있는 enum 은 (a) 가 sw 에서 그 이름을 찾는 순간 멈춥니다. C++ 조회는
     *            같은 이름을 찾으면 후보가 맞지 않아도 더 바깥(전역)으로 가지 않으므로 전역 연산자를 끝내 보지 못합니다.
     *          - sw 안에만 두면: 네임스페이스 없이 전역에 선언한 enum(TestFlag 등)은 (a) 도 (b) 도 sw 를 보지 않아 찾지 못합니다.
     *          그래서 정의는 여기 한 번만 두고 전역에는 아래에서 using 선언으로 끌어와, 로직을 겹치지 않고 두 경우를 모두
     *          덮습니다. `EnumUtil::IsBitFlagEnum<E>` 로 opt-in 하지 않은 타입은 SFINAE 로 후보에서 빠지므로 `RHIBufferUsage` 같은 다른
     *          `operator|` 와 함께 있어도 부딪히지 않습니다.
     *          `SW_INLINE` 을 붙이지 않는 것은 `Macros.h` 를 끌어오지 않기 위해서입니다(constexpr 함수 템플릿은 이미 inline 이고,
     *          몸통이 캐스트 한두 번이라 Release 최적화가 늘 펼칩니다).
     */
    template <typename E, typename = std::enable_if_t<EnumUtil::IsBitFlagEnum<E>::value>>
    constexpr E operator|( E lhs, E rhs ) noexcept
    {
        return EnumUtil::setFlag( lhs, rhs );
    }

    template <typename E, typename = std::enable_if_t<EnumUtil::IsBitFlagEnum<E>::value>>
    constexpr E operator&( E lhs, E rhs ) noexcept
    {
        using Underlying = std::underlying_type_t<E>;
        return static_cast<E>( static_cast<Underlying>( lhs ) & static_cast<Underlying>( rhs ) );
    }

    template <typename E, typename = std::enable_if_t<EnumUtil::IsBitFlagEnum<E>::value>>
    constexpr E operator^( E lhs, E rhs ) noexcept
    {
        using Underlying = std::underlying_type_t<E>;
        return static_cast<E>( static_cast<Underlying>( lhs ) ^ static_cast<Underlying>( rhs ) );
    }

    template <typename E, typename = std::enable_if_t<EnumUtil::IsBitFlagEnum<E>::value>>
    constexpr E operator~( E operand ) noexcept
    {
        using Underlying = std::underlying_type_t<E>;
        return static_cast<E>( ~static_cast<Underlying>( operand ) );
    }

    template <typename E, typename = std::enable_if_t<EnumUtil::IsBitFlagEnum<E>::value>>
    constexpr E& operator|=( E& lhs, E rhs ) noexcept
    {
        return lhs = lhs | rhs;
    }

    template <typename E, typename = std::enable_if_t<EnumUtil::IsBitFlagEnum<E>::value>>
    constexpr E& operator&=( E& lhs, E rhs ) noexcept
    {
        return lhs = lhs & rhs;
    }

    template <typename E, typename = std::enable_if_t<EnumUtil::IsBitFlagEnum<E>::value>>
    constexpr E& operator^=( E& lhs, E rhs ) noexcept
    {
        return lhs = lhs ^ rhs;
    }

} // namespace sw

// ------------------------------------------------------------------------------
// 3) 전역 스코프로 다시 내놓기 — 네임스페이스 없이 선언한 enum(예: 전역 TestFlag)용
// ------------------------------------------------------------------------------
/** @brief 위 sw:: 연산자를 그대로 끌어옵니다. 로직은 여기 없고 전부 sw:: 쪽에만 있습니다. */
// NOLINTBEGIN(google-global-names-in-headers): 네임스페이스 없이 선언한 열거형이 이 연산자를 찾는 길이 전역 using 뿐이다(위 2 절의 @details)
using sw::operator|;
using sw::operator&;
using sw::operator^;
using sw::operator~;
using sw::operator|=;
using sw::operator&=;
using sw::operator^=;
// NOLINTEND(google-global-names-in-headers)
