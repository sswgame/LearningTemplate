/**
 * @file Core/Subsystem/SubsystemSlot.h
 * @brief 타입 하나가 가진 프로세스 범위의 서브시스템 칸입니다 — 바인딩이 찾은 객체 주소를 두고, 창구(`engine::EngineScopeUtil::getSubsystem<T>()`)가 이것만 읽습니다.
 *
 * @details 언리얼 `GEngine->GetEngineSubsystem<T>()` 처럼 타입으로 찾되, 부를 때마다 표를 찾지 않도록 타입마다 칸 하나를 둡니다.
 *          - 선언: 타입의 클래스 본문 안(접근 구역은 상관없다 — 창구는 friend 다)에 `SW_SUBSYSTEM_SLOT( Type, Required, GameVisible );` 한 줄. 필수 여부와
 *            const 여부는 부르는 쪽 TU 가 컴파일 때 알아야 하므로(비어 있을 수 있는 칸에 `getSubsystem` 을 쓰면 컴파일 오류) 형식에 둔다. 게임 모듈 노출도 형식의 사실이라 여기 함께 둔다.
 *          - 정의와 등록: 그 객체를 범위에 넣는 .cpp 의 등록 줄(`SW_ENGINE_SUBSYSTEM` · `SW_ENGINE_SUBSYSTEM_SLOT`, `Engine/Base/Subsystem/EngineSubsystemRegistration.h`)이
 *            칸을 정의하고 엔진의 등록 목록에 단다. 중앙 목록은 없다 — 줄이 둘이면 링크 오류(칸 정의가 둘), 줄이 없으면 그 칸을 읽는 쪽이 링크 오류다.
 *          거는 쪽이 개발 도구뿐인 창구는 `SW_SUBSYSTEM_SLOT_WITH( Type, Type, build::PresentInDev<SubsystemSlot>, Optional, GameVisible );` 로 선언한다 — 배포는 칸 저장 · 등록이 없고 조회가 컴파일 때 nullptr 이다.
 *          칸은 그 타입의 정적 데이터 멤버라 타입이 속한 이미지(Engine · DevTools)에 하나뿐이다 — 타입을 그 모듈의 매크로(`SW_API` · `SW_DEV_TOOLS_API`)로 내보낸다(내보낸 클래스의 멤버에 또 붙이면 clang 이 멈춘다).
 *          헤더 템플릿의 정적 데이터(인라인 변수)는 Windows 에서 DLL 마다 따로 생겨 칸으로 쓰지 않는다. Core 는 칸의 모양만 안다 — 무엇을 묶는지는 엔진의 등록이 정한다.
 *          왜 클래스 안인가. 예전 칸은 클래스 뒤에 둔 `SubsystemSlotOf<T>` 명시적 특수화라, 사용이 먼저 오면 기본 템플릿이 인스턴스화되고 뒤의 특수화가
 *          ill-formed 였다 — clang · gcc 만 잡고 MSVC 는 지나갔다(옛 린트 service-slot-order 는 같은 파일만 봤다). 선언이 형식의 일부면 형식이 완전한 곳 어디서나 칸이 보이고,
 *          불완전할 때 먼저 쓴 TU 는 매크로의 완전 클래스 문맥 검사(`static_assert`)가 모든 컴파일러에서 멈춘다(언리얼 `GENERATED_BODY` 처럼 선언을 형식 안에 둔다).
 *          엔진 범위에 거는 형식은 모두 칸을 선언한다(`SW_ENGINE_SUBSYSTEM` 이 칸을 정의하므로 빠지면 컴파일 오류다). 칸을 선언하지 않은 타입(코어 범위 · 게임 · 에디터의 형식)은 기본 템플릿(`kRegistered == false`)이고,
 *          창구는 범위를 올라가며 찾는다(`engine::EngineScopeUtil::findSubsystem<T>()`).
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/TypeAliases.h"

#include <type_traits>

namespace sw
{
    class Subsystem;

    /** @brief 서브시스템 칸입니다. 바인딩 전 · 묶을 객체가 없으면 nullptr 입니다. 아무것도 소유하지 않는다(소유는 범위). */
    struct SubsystemSlot
    {
        void*            _pBound; ///< 묶은 객체(그 타입으로 바꾼 주소)
        const Subsystem* _pOwner; ///< 그 객체를 가진, 묶은 범위의 컬렉션이 소유한 서브시스템(빌려 건 객체는 nullptr). 창구가 초기화 중 의존 검사에 알린다(`SubsystemCollection::recordInitializeLookup`)
    };

    namespace build
    {
        /** @brief 배포의 개발 창구 칸입니다. 늘 형식의 정적 멤버(`SW_SUBSYSTEM_SLOT_WITH`)라 객체 크기에 들지 않아, 등록 줄이 정의할 수 있게 생성자를 막지 않는다. */
        template <>
        struct AbsentInShipping<SubsystemSlot>
        {
        };
    } // namespace build

    /**
     * @brief 서브시스템이 제 범위 밖의 어디까지 보이는지입니다. 형식이 한 번 적는다. 엔진 칸을 선언한 형식은 칸 선언의 셋째 인자, 그 밖에는 형식 상수 `kSubsystemVisibility` 다(`kSubsystemVisibilityOf`).
     * @details 뒤의 값일수록 넓다. 게임 모듈에 닿는 길은 `GameVisible` 칸과 모듈이 공개한 서브시스템(`SW_MODULE_SUBSYSTEM`)뿐이다. 언리얼 `UEditorSubsystem`(에디터만 찾는 서브시스템)과 같은 경계다.
     *          서브시스템이 드러낸 멤버(`SubsystemCollection::exposeMember`)는 그 멤버의 형식이 선언한다.
     */
    enum class SubsystemVisibility : uint8
    {
        ScopeOnly,   ///< 제 범위와 그 아래 범위의 조회에만 보인다(기본)
        HostOnly,    ///< 호스트 모듈(에디터)의 범위에도 보인다. 게임 모듈은 찾지 못한다
        GameVisible, ///< 게임 모듈(SWGame)의 범위에도 건다
    };

    /** @brief 칸 선언이 형식에 남기는 값입니다(`SW_SUBSYSTEM_SLOT` 의 숨은 friend 가 돌려주는 형식 — 평가하지 않는 문맥에서만 쓴다). */
    template <class TAccess, Requirement requirement, SubsystemVisibility visibility, bool bAbsent>
    struct SubsystemSlotTraits
    {
        static_assert( bAbsent == false || requirement == Requirement::Optional, "a slot that shipping does not have is Optional" );
        static constexpr bool                kIsAbsent    = bAbsent; ///< 배포의 개발 창구(`build::PresentInDev` 저장) — 저장이 없다
        static constexpr Requirement         kRequirement = requirement;
        static constexpr SubsystemVisibility kVisibility  = visibility;
        using Access                                      = TAccess;
    };

    /** @brief 타입 @p T 의 서브시스템 칸입니다. 칸을 선언하지 않은 타입은 이 기본 템플릿입니다. 둘째 인자는 아래 부분 특수화가 고르는 자리다(C++17 — concept 대신 void_t). */
    template <class T, class = void>
    struct SubsystemSlotOf
    {
        static constexpr bool kRegistered = false;
        static constexpr bool kIsAbsent   = false;
        using Access                      = T;
    };

    /** @brief 클래스 안에 칸을 선언한 타입(`SW_SUBSYSTEM_SLOT`)의 칸입니다 — 숨은 friend 라 ADL 로만 보이고 접근 구역과 무관하다. 칸은 그 타입의 정적 멤버이고 이 템플릿이 friend 로 읽는다. */
    template <class T>
    struct SubsystemSlotOf<T, std::void_t<decltype( getSubsystemSlotTraits( static_cast<T*>( nullptr ) ) )>>
    {
        using Traits                                      = decltype( getSubsystemSlotTraits( static_cast<T*>( nullptr ) ) );
        static constexpr bool                kRegistered  = true;
        static constexpr Requirement         kRequirement = Traits::kRequirement;
        static constexpr SubsystemVisibility kVisibility  = Traits::kVisibility;
        static constexpr const utf8*         kTypeName    = T::kSubsystemSlotTypeName;
        using Access                                      = typename Traits::Access;
        using Storage                                     = decltype( T::s_subsystemSlot ); ///< 칸의 저장 형식 — 배포의 개발 창구는 빈 것
        static constexpr bool kIsAbsent                   = Traits::kIsAbsent;

        /** @brief 칸입니다(형식의 정적 멤버 — 정의는 등록 줄). 창구의 빠른 길이라 강제 인라인이다. */
        SW_INLINE static SubsystemSlot& getSlot() noexcept { return T::s_subsystemSlot; }
    };

    /** @brief 형식 @p T 의 보임입니다. 칸 선언의 값, 없으면 형식 상수 `kSubsystemVisibility`, 그것도 없으면 `ScopeOnly` 다. */
    template <typename T, typename = void>
    inline constexpr SubsystemVisibility kSubsystemVisibilityOf = SubsystemVisibility::ScopeOnly;
    template <typename T>
    inline constexpr SubsystemVisibility kSubsystemVisibilityOf<T, std::enable_if_t<SubsystemSlotOf<T>::kRegistered>> = SubsystemSlotOf<T>::kVisibility;
    template <typename T>
    inline constexpr SubsystemVisibility kSubsystemVisibilityOf<T, std::enable_if_t<SubsystemSlotOf<T>::kRegistered == false, std::void_t<decltype( T::kSubsystemVisibility )>>> = T::kSubsystemVisibility;
} // namespace sw

/**
 * @brief 타입 @p Type 의 서브시스템 칸을 선언합니다. @p requirement 는 `Required` · `Optional`, @p visibility 는 `GameVisible` · `HostOnly` · `ScopeOnly`(`SubsystemVisibility`)입니다.
 *        클래스 본문 안에 두고, 클래스는 그 모듈의 매크로(`SW_API` · `SW_DEV_TOOLS_API`)로 내보낸다(.cpp 안의 형식은 빼도 된다). 칸이 형식의 정적 멤버라 형식은 외부 연결이어야 한다(이름 없는 이름공간에 두지 않는다).
 */
#define SW_SUBSYSTEM_SLOT( Type, requirement, visibility ) SW_SUBSYSTEM_SLOT_WITH( Type, Type, ::sw::SubsystemSlot, requirement, visibility )

/**
 * @brief `SW_SUBSYSTEM_SLOT` 에 창구가 돌려줄 형식과 칸의 저장 형식까지 적습니다.
 * @details - @p AccessType: 읽기 전용 값 묶음(설정 · 기본 에셋 표)은 `const Type`, 그 밖에는 `Type` 이다.
 *          - @p StorageType: 거는 쪽이 개발 도구뿐인 창구는 `build::PresentInDev<SubsystemSlot>` 이고 늘 `Optional` 이다. 배포는 저장 · 등록이 없고 조회(`findSubsystem`)가 컴파일 때 nullptr 이다.
 *            런타임이 거는 창구에는 쓰지 않는다. 그 밖에는 `SubsystemSlot` 이다.
 *
 *          마지막 멤버 함수는 완전 클래스 문맥이라 형식이 완전할 때 칸을 다시 찾는다 — 그 전에 형식이 불완전한 채로 `SubsystemSlotOf<Type>` 을 쓴 TU 는 기본 템플릿이 굳어 거기서 멈춘다.
 */
#define SW_SUBSYSTEM_SLOT_WITH( Type, AccessType, StorageType, requirement, visibility )                                                                                                                                                           \
    template <class, class>                                                                                                                                                                                                                        \
    friend struct ::sw::SubsystemSlotOf;                                                                                                                                                                                                           \
    friend ::sw::SubsystemSlotTraits<AccessType, ::sw::Requirement::requirement, ::sw::SubsystemVisibility::visibility, ::sw::build::IsAbsentInShipping<StorageType>::kValue> getSubsystemSlotTraits( Type* ) noexcept;                            \
    static constexpr const ::utf8*                                                                                                                                            kSubsystemSlotTypeName = #Type;                                      \
    static StorageType                                                                                                                                                        s_subsystemSlot; /* 정의는 칸 등록 줄(`SW_ENGINE_SUBSYSTEM_SLOT`) */ \
    [[maybe_unused]] static void                                                                                                                                              requireSubsystemSlotDeclaredBeforeUse() noexcept                     \
    {                                                                                                                                                                                                                                              \
        static_assert( ::sw::SubsystemSlotOf<Type>::kRegistered, #Type " was used (getSubsystem / findSubsystem) while incomplete - include its header first" );                                                                                   \
        static_assert( std::is_same_v<std::remove_const_t<AccessType>, Type>, #Type ": the slot hands out Type or const Type" );                                                                                                                   \
    }                                                                                                                                                                                                                                              \
    static_assert( true, "" )
