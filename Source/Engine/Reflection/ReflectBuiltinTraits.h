/**
 * @file ReflectBuiltinTraits.h
 * @brief 내장 타입 한 줄의 모양(`ReflectBuiltinLayout`) · 역할(`ReflectBuiltinRole`)입니다. 값만 있는 헤더라 ReflectionParser 도 엔진 값 형식 없이 이것만 읽는다.
 */
#pragma once
#include "Core/Foundation/EnumUtil.h"
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    /**
     * @brief 내장 타입의 메모리 모양입니다(`ReflectBuiltins.xxx` 의 Layout 칸). 상태 직렬화 · 상태 해시 · UI 애니메이션이 타입 이름 목록 대신 이것으로 가른다.
     * @details 멤버 이름 · 형식 · 오프셋은 `ReflectedValue.cpp` 가 컴파일 때 본다 — 어긋나면 Engine 빌드가 멈춘다.
     */
    enum class ReflectBuiltinLayout : uint8
    {
        None,    ///< 성분 규칙이 없다(핸들 · 글 · 압축 타입) — 쓰는 곳마다 손 처리기
        Number,  ///< 산술 스칼라 하나
        Float32, ///< float32 성분 여럿(선언 순서, 빈틈 없음)
        Int32,   ///< int32 성분 여럿(선언 순서, 빈틈 없음)
        Angle,   ///< 라디안 float32 하나(`Radians`)
        Ticks,   ///< int64 틱 수 하나(시각 `TimePoint`). 산술 형식이 아니라 숫자 갈래는 아니고, 레이아웃 스키마는 int64 정수 칸으로 싣는다
    };

    /** @brief 내장 타입의 역할 비트입니다(`ReflectBuiltins.xxx` 의 Roles 칸). 열거자 이름은 칸 철자와 같다(`ReflectBuiltinTraitTable` 이 칸을 식으로 읽는다). */
    enum class ReflectBuiltinRole : uint8
    {
        None   = 0,
        Interp = 1 << 0, ///< 값 트랙 · UI 애니메이션이 섞는다(언리얼 `UPROPERTY( Interp )`)
        State  = 1 << 1, ///< `PROPERTY( RuntimeState )` 칸이 될 수 있다. 상태 직렬화 · 상태 해시가 싣는다(범위는 같은 프로세스의 롤백 · 리플레이 · 스냅샷)
    };

    // ReflectionParser 가 이 헤더를 컴파일하므로 ENUM( Flags ) 대신 트레이트를 손으로 연다.
    template <>
    struct IsBitFlagEnum<ReflectBuiltinRole> : std::true_type
    {
    };

    /** @brief 내장 타입 한 줄의 모양 · 역할입니다. */
    struct ReflectBuiltinTraits
    {
        ReflectBuiltinLayout _layout;
        ReflectBuiltinRole   _roles;

        constexpr bool hasRole( const ReflectBuiltinRole role ) const { return EnumUtil::hasFlag( _roles, role ); }
        /** @brief 상태 칸이 될 수 있는 산술 스칼라 하나인지입니다 — 상태 직렬화와 상태 해시가 같은 판정으로 수를 고른다. */
        constexpr bool isStateNumber() const { return hasRole( ReflectBuiltinRole::State ) && _layout == ReflectBuiltinLayout::Number; }
    };

// Layout 칸 철자 → 열거자. `f32(_x,_y)` 는 토큰 붙이기로 `SW_BUILTIN_LAYOUT_KIND_f32(_x,_y)` 가 되어 멤버를 버린다.
#define SW_BUILTIN_LAYOUT_KIND_none       ReflectBuiltinLayout::None
#define SW_BUILTIN_LAYOUT_KIND_num        ReflectBuiltinLayout::Number
#define SW_BUILTIN_LAYOUT_KIND_f32( ... ) ReflectBuiltinLayout::Float32
#define SW_BUILTIN_LAYOUT_KIND_i32( ... ) ReflectBuiltinLayout::Int32
#define SW_BUILTIN_LAYOUT_KIND_angle      ReflectBuiltinLayout::Angle
#define SW_BUILTIN_LAYOUT_KIND_ticks      ReflectBuiltinLayout::Ticks
} // namespace sw
