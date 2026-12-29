/**
 * @file Core/Subsystem/DelegateSubsystem.h
 * @brief 이름 · 의존 · 몸통 람다로 서는 서브시스템 둘입니다. 몸통이 함수 하나를 부르는 일뿐인 서브시스템마다 `Subsystem` 파생 클래스를 만들지 않는다.
 * @details 수명마다 하나다. 프로세스 수명은 시작 · 정지를(`DelegateSubsystem`), 게임 인스턴스 수명은 경계의 비우기 · 남은 상태 이름을(`DelegateGameInstanceSubsystem`) 람다로 받는다.
 *          수명은 형식이 정한다(`kSubsystemLifetimeMatches` — 경계 함수를 재정의한 형식이 게임 인스턴스 수명이다). 그래서 한 형식으로 둘을 겸하지 않는다.
 *          같은 형식이 여럿이라 형식으로 찾게 하지 않고 목록에만 더한다(`SubsystemCollection::add`). 엔진 등록에서는 주인 등록의 공장이 더한다.
 *          언리얼은 이런 짝도 서비스마다 `USubsystem` 파생으로 둔다. 여기서는 몸통이 한 줄인 짝을 형식 하나로 모았다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Subsystem/Subsystem.h"

namespace sw
{
    /**
     * @class DelegateSubsystem
     * @brief 이름 · 의존 · 시작 · 정지로 서는 프로세스 수명 서브시스템입니다. 시작이 false 를 돌려주면 기동이 멈추고, 시작 · 정지는 비워 둘 수 있다.
     */
    class SW_API DelegateSubsystem final : public Subsystem
    {
    public:
        using StartDelegate = Delegate<bool()>;
        using StopDelegate  = Delegate<void()>;

        static constexpr MemoryTag kSubsystemMemoryTag = MemoryTag::EngineMisc; ///< 짝 객체 자체의 용도다. 시작이 할당하는 용도는 생성자의 `memoryTag` 가 정한다

        /**
         * @param pName 프로그램 내내 사는 글(의존 선언이 이 글로 찾는다) @param memoryTag 시작이 할당하는 용도(`Subsystem::getSubsystemMemoryTag`, 예: 에디터 기동 단계는 `MemoryTag::Editor`)
         * @param listDependency 프로세스 수명 배열(`static constexpr`)
         * @param listDependent 이것 뒤에 서야 하는 이름(역방향 의존, `Subsystem::getSubsystemDependents`). 프로세스 수명 배열
         */
        DelegateSubsystem( const utf8* pName, MemoryTag memoryTag, span<const utf8* const> listDependency, StartDelegate onStart, StopDelegate onStop, span<const utf8* const> listDependent = {} );

        SubsystemInitResult     initializeSubsystem() override;
        void                    shutdownSubsystem() override;
        const utf8*             getSubsystemName() const override { return _pName; }
        span<const utf8* const> getSubsystemDependencies() const override { return _listDependency; }
        span<const utf8* const> getSubsystemDependents() const override { return _listDependent; }

    private:
        const utf8*             _pName;
        span<const utf8* const> _listDependency;
        span<const utf8* const> _listDependent;
        StartDelegate           _onStart;
        StopDelegate            _onStop;
    };

    /**
     * @class DelegateGameInstanceSubsystem
     * @brief 프로세스 수명 주인(렌더러 · 에셋 매니저)이 든 상태 가운데 게임 인스턴스 몫을 경계에서 비우는 짝입니다.
     * @details 주인은 프로세스 수명이라 경계 함수를 재정의할 수 없다(`kSubsystemLifetimeMatches`). 그래서 경계는 이 짝이 받아 주인의 함수로 넘긴다.
     *          짝이 넘기는 것은 그리기 · 진단 값뿐이라 키에 싣지 않는다(`presentation`). 싣는 상태가 생기면 이 형식이 아니라 제 서브시스템을 만든다.
     */
    class SW_API DelegateGameInstanceSubsystem final : public Subsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState    = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 주인의 그리기 · 진단 값
        static constexpr MemoryTag                kSubsystemMemoryTag = MemoryTag::EngineMisc;                    ///< 짝 객체 자체의 용도다(초기화가 할당하지 않는다)

        using ResetDelegate = Delegate<void( GameInstanceBoundary )>;
        using FindDelegate  = Delegate<const utf8*()>;

        /**
         * @param pName 프로그램 내내 사는 글 @param listDependency 주인 이름이 든 프로세스 수명 배열 @param host 도는 호스트(주인과 같게)
         * @param onReset 경계에서 비우기 @param onFind 남은 상태의 이름(비워 두면 늘 nullptr)
         */
        DelegateGameInstanceSubsystem( const utf8* pName, span<const utf8* const> listDependency, SubsystemHostMask host, ResetDelegate onReset, FindDelegate onFind );

        const utf8*             getSubsystemName() const override { return _pName; }
        span<const utf8* const> getSubsystemDependencies() const override { return _listDependency; }
        SubsystemHostMask       getSubsystemHost() const override { return _host; }
        void                    resetGameInstanceState( GameInstanceBoundary boundary ) override;
        const utf8*             findGameInstanceStateName() const override;

    private:
        const utf8*             _pName;
        span<const utf8* const> _listDependency;
        ResetDelegate           _onReset;
        FindDelegate            _onFind;
        SubsystemHostMask       _host;
    };

    static_assert( kSubsystemLifetimeMatches<DelegateSubsystem, SubsystemLifetime::Process>, "DelegateSubsystem 은 프로세스 수명 형식이다" );
    static_assert( kSubsystemLifetimeMatches<DelegateGameInstanceSubsystem, SubsystemLifetime::GameInstance>, "DelegateGameInstanceSubsystem 은 게임 인스턴스 수명 형식이다" );
} // namespace sw
