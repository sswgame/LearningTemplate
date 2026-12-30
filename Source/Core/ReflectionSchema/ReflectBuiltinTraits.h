/**
 * @file ReflectBuiltinTraits.h
 * @brief 내장 타입 한 줄의 모양(`ReflectBuiltinLayout`) · 역할(`ReflectBuiltinRole`)입니다. 값만 있는 헤더라 ReflectionParser 도 엔진 값 형식 없이 이것만 읽는다.
 */
#pragma once
#include "Core/Base/EnumUtil.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /**
     * @brief 내장 타입 모양의 목록입니다. 모양을 더하면 여기 한 줄이다 — 열거자(`ReflectBuiltinLayout`) · `ReflectBuiltins.xxx` 의 Layout 칸 철자 · 성분 수 · 상태에 실리는 길 · 범위 성분 형식이 함께 나온다.
     * @details 칸은 열거자, Layout 칸 철자(`ReflectBuiltinLayoutSpelling` 의 이름이 된다), 성분 수 식(`typeSize` 는 그 줄 C++ 타입의 크기 — `ReflectBuiltinTraits::getComponentCount`),
     *          상태 직렬화 · 상태 해시가 싣는 길(`ReflectBuiltinStateForm`), 섞는 길이 있는가(`ReflectBuiltinTraits::isInterpLayout` — Interp 역할은 이런 모양에만 붙는다),
     *          성분을 멤버로 드는가(`ReflectBuiltinTraits::hasMemberComponents` — Members 칸이 차야 하는 모양),
     *          성분 범위(Min · Max)를 읽는 성분 형식(`PropertyInfo::readRangeComponents`, `void` 면 성분 범위가 없다. 성분 수 칸이 0 이면 값 하나다)이다.
     *          멤버 이름 · 형식 · 오프셋 · 크기는 `ReflectedValue.cpp` 의 `SW_BUILTIN_LAYOUT_CHECK_<철자>` 가 컴파일 때 본다 — 새 모양은 그 검사를 함께 적는다(없으면 Engine 빌드가 멈춘다).
     */
    // clang-format off
#define SW_REFLECT_BUILTIN_LAYOUT_LIST( X ) \
    X( None,    none,  0,                            Hand,       false, false, void    ) /* 성분 규칙이 없다(핸들 · 글 · 압축 타입) — 쓰는 곳마다 손 처리기 */ \
    X( Number,  num,   1,                            Number,     true,  false, void    ) /* 산술 스칼라 하나(범위는 수 칸 경로가 읽는다) */ \
    X( Float32, f32,   typeSize / sizeof( float32 ), Float32s,   true,  true,  float32 ) /* float32 성분 여럿(선언 순서, 빈틈 없음) */ \
    X( Int32,   i32,   typeSize / sizeof( int32 ),   Int32s,     false, true,  int32   ) /* int32 성분 여럿(선언 순서, 빈틈 없음) */ \
    X( Angle,   angle, 1,                            Float32s,   true,  false, void    ) /* 라디안 float32 하나(`Radians`) */ \
    X( Ticks,   ticks, 0,                            NotCarried, false, false, int64   ) /* int64 틱 수 하나(시각 `TimePoint`). 산술 형식이 아니라 숫자 갈래는 아니고, 레이아웃 스키마는 int64 정수 칸으로 싣는다. State 가 아니다 — 달려면 상태 직렬화 · 해시에 시각 칸을 더한다 */
    // clang-format on

    /**
     * @brief 내장 타입의 메모리 모양입니다(`SW_REFLECT_BUILTIN_LAYOUT_LIST`). 상태 직렬화 · 상태 해시 · UI 애니메이션이 타입 이름 목록 대신 이것으로 가른다.
     * @details 멤버 이름 · 형식 · 오프셋은 `ReflectedValue.cpp` 가 컴파일 때 본다 — 어긋나면 Engine 빌드가 멈춘다.
     */
    enum class ReflectBuiltinLayout : uint8
    {
#define SW_REFLECT_BUILTIN_LAYOUT_ENUMERATOR( id, spelling, componentCount, stateForm, bInterp, bMembers, rangeType ) id,
        SW_REFLECT_BUILTIN_LAYOUT_LIST( SW_REFLECT_BUILTIN_LAYOUT_ENUMERATOR )
#undef SW_REFLECT_BUILTIN_LAYOUT_ENUMERATOR
    };

    /** @brief `ReflectBuiltins.xxx` 의 Layout 칸 철자(`none` · `num` · `f32` …)를 열거자로 읽게 하는 이름입니다. 표를 펼치는 쪽이 `ReflectBuiltinLayoutSpelling::Layout` 으로 적는다 — 모르는 철자는 컴파일되지 않는다. */
    struct ReflectBuiltinLayoutSpelling
    {
#define SW_REFLECT_BUILTIN_LAYOUT_SPELLING( id, spelling, componentCount, stateForm, bInterp, bMembers, rangeType ) static constexpr ReflectBuiltinLayout spelling = ReflectBuiltinLayout::id;
        SW_REFLECT_BUILTIN_LAYOUT_LIST( SW_REFLECT_BUILTIN_LAYOUT_SPELLING )
#undef SW_REFLECT_BUILTIN_LAYOUT_SPELLING
    };

    /**
     * @brief 상태 직렬화(`StateIO::reflected`) · 상태 해시(`Component::hashCombineState`)가 State 줄을 싣는 길입니다. 모양마다 하나다(`SW_REFLECT_BUILTIN_LAYOUT_LIST`).
     * @details 성분으로 싣는 길을 더하면 `ReflectBuiltinInfo::visitStateComponents` 의 갈래 하나를 함께 적는다. 직렬화 · 해시는 그 걷기로 성분을 받아 길을 묻지 않는다.
     */
    enum class ReflectBuiltinStateForm : uint8
    {
        NotCarried, ///< 실을 길이 없다 — 이 모양의 줄은 State 가 될 수 없다
        Hand,       ///< 줄마다 손 처리기 — `ReflectBuiltinTraitTable::hasStateHandHandler` 의 줄만 실린다
        Number,     ///< 그 산술 타입 그대로
        Float32s,   ///< float32 를 성분 수만큼
        Int32s,     ///< int32 를 성분 수만큼
    };

    /** @brief 모양 하나의 값 칸입니다(`SW_REFLECT_BUILTIN_LAYOUT_LIST`). */
    struct ReflectBuiltinLayoutInfo
    {
        ReflectBuiltinStateForm _stateForm;
        bool                    _bInterp;
        bool                    _bMembers;
    };

    /** @brief 모양마다 한 줄, 열거자 순서입니다(목록 하나가 열거와 이 표를 함께 낸다). */
    inline constexpr ReflectBuiltinLayoutInfo kArrReflectBuiltinLayoutInfo[] = {
#define SW_REFLECT_BUILTIN_LAYOUT_INFO( id, spelling, componentCount, stateForm, bInterp, bMembers, rangeType ) { ReflectBuiltinStateForm::stateForm, bInterp, bMembers },
        SW_REFLECT_BUILTIN_LAYOUT_LIST( SW_REFLECT_BUILTIN_LAYOUT_INFO )
#undef SW_REFLECT_BUILTIN_LAYOUT_INFO
    };

    /** @brief 내장 타입의 역할 비트입니다(`ReflectBuiltins.xxx` 의 Roles 칸). 열거자 이름은 칸 철자와 같다(`ReflectBuiltinTraitTable` 이 칸을 식으로 읽는다). */
    enum class ReflectBuiltinRole : uint8
    {
        None   = 0,
        Interp = 1 << 0, ///< 값 트랙 · UI 애니메이션이 섞는다(언리얼 `UPROPERTY( Interp )`)
        State  = 1 << 1, ///< `PROPERTY( RuntimeState )` 칸이 될 수 있다. 상태 직렬화 · 상태 해시가 싣는다(범위는 같은 프로세스의 롤백 · 리플레이 · 스냅샷)
        Fixed  = 1 << 2, ///< 크기가 고정된 컨테이너(CONTAINER 줄만 적는다)
    };

    // ReflectionParser 가 이 헤더를 컴파일하므로 ENUM( Flags ) 대신 트레이트를 손으로 연다.
    template <>
    struct EnumUtil::IsBitFlagEnum<ReflectBuiltinRole> : std::true_type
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

        /** @brief 이 모양을 상태 직렬화 · 상태 해시가 싣는 길입니다. State 역할인 줄에서만 뜻이 있다(부르는 쪽이 역할을 먼저 본다). */
        constexpr ReflectBuiltinStateForm getStateForm() const { return kArrReflectBuiltinLayoutInfo[static_cast<size_t>( _layout )]._stateForm; }

        /** @brief 성분마다 싣는 State 줄인지입니다(손 처리기 줄이 아니다). `ReflectBuiltinInfo::visitStateComponents` 가 걷는 줄이다. */
        constexpr bool hasStateComponents() const { return hasRole( ReflectBuiltinRole::State ) && getStateForm() != ReflectBuiltinStateForm::Hand && getStateForm() != ReflectBuiltinStateForm::NotCarried; }

        /** @brief 이 모양인 타입(크기 @p typeSize 바이트)의 성분 수입니다 — f32 · i32 는 멤버 수, num · angle 은 1, none · ticks 는 0 입니다. */
        constexpr uint8 getComponentCount( const size_t typeSize ) const
        {
            switch ( _layout )
            {
#define SW_REFLECT_BUILTIN_LAYOUT_COMPONENT_COUNT( id, spelling, componentCount, stateForm, bInterp, bMembers, rangeType ) \
    case ReflectBuiltinLayout::id:                                                                                         \
        return static_cast<uint8>( componentCount );
                SW_REFLECT_BUILTIN_LAYOUT_LIST( SW_REFLECT_BUILTIN_LAYOUT_COMPONENT_COUNT )
#undef SW_REFLECT_BUILTIN_LAYOUT_COMPONENT_COUNT
            }
            return 0;
        }

        /** @brief 값 트랙 · UI 애니메이션이 섞는 길이 있는 모양인지입니다. Interp 역할은 이런 모양의 줄에만 붙는다 — 엔진의 컴파일 때 검사와 파서의 줄 검사가 이 판정 하나를 쓴다. */
        static constexpr bool isInterpLayout( const ReflectBuiltinLayout layout ) { return kArrReflectBuiltinLayoutInfo[static_cast<size_t>( layout )]._bInterp; }

        /** @brief 성분을 멤버로 든 모양인지입니다(`ReflectBuiltins.xxx` 의 Members 칸이 차 있어야 하고, 레이아웃 스키마가 멤버마다 칸으로 싣는다). */
        static constexpr bool hasMemberComponents( const ReflectBuiltinLayout layout ) { return kArrReflectBuiltinLayoutInfo[static_cast<size_t>( layout )]._bMembers; }
    };

    // 목록의 두 칸이 뜻대로 읽히는지 — 칸 차례를 바꿔 적으면 여기서 멈춘다.
    static_assert( ReflectBuiltinTraits::isInterpLayout( ReflectBuiltinLayout::Angle ) && ReflectBuiltinTraits::isInterpLayout( ReflectBuiltinLayout::Int32 ) == false, "the interp column of the layout list is misread" );
    static_assert( ReflectBuiltinTraits::hasMemberComponents( ReflectBuiltinLayout::Int32 ) && ReflectBuiltinTraits::hasMemberComponents( ReflectBuiltinLayout::Angle ) == false,
                   "the members column of the layout list is misread" );
} // namespace sw
