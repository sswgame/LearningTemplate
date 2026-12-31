/**
 * @file DevCallTable.h
 * @brief 런타임이 부르고 개발 모듈이 구현하는 인터페이스를 한 줄씩 모은 표(`DevCallTable`)와 부르는 매크로(`SW_DEV_CALL`), 거는 등록자(`DevCallRegistration`)입니다.
 * @details 실행 중 그 자리에서 도는 개발 코드(검사 · 기록)를 런타임에서 `#if` 로 가르지 않는다. 런타임은 표의 인터페이스를 부르기만 하고 개발 모듈(`Source/Dev`)이 구현을 정적으로 건다.
 *          하나 더할 때 고치는 기존 줄은 표의 한 줄이고, 나머지는 인터페이스 헤더와 개발 구현 .cpp 다. 객체에는 멤버를 더하지 않는다.
 *
 *              // 런타임의 .cpp. 걸린 구현이 없으면 인자도 계산하지 않는다
 *              SW_DEV_CALL( _animationPose, onPoseReady( *this, _localPose, "base pose" ) );
 *              // 개발 구현의 .cpp
 *              const AnimationPoseValidator                                              s_animationPoseValidator{};
 *              const DevCallRegistration<&DevCallTable::_animationPose>::AutoRegister s_animationPoseValidatorAutoRegister{ &s_animationPoseValidator };
 *
 *          런타임은 값을 돌려받지 않는다. 앞뒤를 견주는 검사는 시작 · 끝을 따로 부르고 앞 값은 구현이 든다. 개발 구현이 동작을 바꾸는 자리는 기본 동작을 넣은 지역 변수를
 *          out 인자로 넘긴다(`bool bIssueDraw = true; SW_DEV_CALL( <멤버>, <함수>( record, bIssueDraw ) );`) — 배포와 걸리지 않은 때는 기본값 그대로다.
 *          패스 · 유닛 · 로드 단위로 불리는 것만 둔다. 원소 · 잠금마다 도는 검사는 컴파일에서 빠지는 매크로로 남긴다(`docs/agents/CppStyle.md`).
 *          언리얼 `FCoreDelegates` 처럼 구조체 하나에 한 줄씩 두되, 언리얼과 달리 배포에는 저장과 호출이 없다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Registry/RegistrationUtil.h"
#include "Core/Registry/StaticAutoRegister.h"

namespace sw
{
    /**
     * @struct DevCallTable
     * @brief 개발 구현을 거는 대상의 표입니다. 인터페이스는 그 줄에서 앞서 선언하므로(`const class I…`) include 를 더하지 않습니다. 부르는 .cpp 가 인터페이스 헤더를 읽습니다.
     * @details 어느 스레드에서나 부른다(원자 읽기 하나). 여러 스레드가 함께 부르는 인터페이스는 `const` 로 적어 구현이 잠금 없는 상태를 갖지 않게 한다.
     */
    struct DevCallTable
    {
        Subscription::Target<build::PresentInDev<const class IAnimationPoseValidator>, Subscription::Capacity::Single> _animationPose{ "AnimationPose" };
        Subscription::Target<build::PresentInDev<const class IGameplayReadListener>, Subscription::Capacity::Single>   _gameplayRead{ "GameplayRead" };
        Subscription::Target<build::PresentInDev<class IObjectPoolListener>, Subscription::Capacity::Single>           _objectPool{ "ObjectPool" };
        Subscription::Target<build::PresentInDev<class ISceneLoadListener>, Subscription::Capacity::Single>            _sceneLoad{ "SceneLoad" };
        Subscription::Target<build::PresentInDev<class ISequencePlaybackListener>, Subscription::Capacity::Single>     _sequencePlayback{ "SequencePlayback" };
        Subscription::Target<build::PresentInDev<class IStateRestoreValidator>, Subscription::Capacity::Single>        _stateRestore{ "StateRestore" };
        Subscription::Target<build::PresentInDev<const class IRenderFrameSink>, Subscription::Capacity::Single>        _renderFrame{ "RenderFrame" };
        Subscription::Target<build::PresentInDev<const class IRHIUsageSink>, Subscription::Capacity::Single>           _rhiUsage{ "RHIUsage" };

        static SW_API DevCallTable s_table; ///< 정의는 .cpp 에 하나다. 헤더에 두면 DLL 마다 표가 생겨 건 구현이 런타임에 보이지 않는다
    };

    /**
     * @struct DevCallRegistration
     * @brief 표의 대상 @p kMember 에 개발 구현을 거는 정적 등록자(`AutoRegister`)를 고릅니다. 둘째 구현은 오류 로그로 거절하고, 모듈이 내려가면 구독이 풀려 대상이 빕니다.
     * @details 불변식 검사의 구현은 등록 줄을 `#if defined( SW_DO_CHECKS )` 안에 둔다 — 벤치 구성(Ninja-Release-NoChecks)은 개발 모듈을 싣지만 검사 비용은 없어야 한다.
     */
    template <auto kMember>
    struct DevCallRegistration
    {
        using Item         = decltype( ( DevCallTable::s_table.*kMember ).get() );
        using AutoRegister = SubscribeAutoRegister<DevCallRegistration, Item>;

        [[nodiscard]] static Subscription subscribe( Item pImplementation )
        {
            return RegistrationUtil::bindOrLogError( DevCallTable::s_table.*kMember, pImplementation, "dev implementation" );
        }
    };
} // namespace sw

/**
 * @brief 개발 구현의 함수를 부릅니다. 걸린 구현이 없으면 인자도 계산하지 않고, 배포에서는 문장이 버려집니다(컴파일은 되어 배포에서만 쓰지 않는 변수가 생기지 않는다).
 * @param entry `DevCallTable` 의 멤버 이름입니다. 나머지는 부를 함수와 인자(`onPoseReady( … )`)입니다.
 */
#define SW_DEV_CALL( entry, ... )                                                           \
    do                                                                                      \
    {                                                                                       \
        if constexpr ( ::sw::build::kShipping == false )                                    \
        {                                                                                   \
            if ( auto* const pDevImplementation = ::sw::DevCallTable::s_table.entry.get() ) \
                pDevImplementation->__VA_ARGS__;                                            \
        }                                                                                   \
    } while ( false )
