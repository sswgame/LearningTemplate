/**
 * @file ReplayBarHostSubsystem.h
 * @brief 리플레이 재생 막대(`ReplayBar`)를 재생 수명에 맞춰 여닫는 클라이언트 쪽 호스트입니다.
 * @details 리플레이 세션(`ReplaySubsystem`)은 Runtime 이라 UI 를 모른다. 이 호스트가 세션의 재생 상태를 프레임마다 보고, 재생(킬캠 제외)이 시작되면 막대를 열고
 *          매 프레임 막대를 맞추며 재생이 끝나면 닫는다. 명령줄 재생(`-replay`)도 시나리오 단계(`ReplayStartPlayback`)도 같은 시작(`startPlayback`)을 거치므로 둘 다 막대가 열린다.
 *          언리얼 데모 재생이 관전자 HUD(`ADemoNetDriver` 의 관전 컨트롤러 · 리플레이 UI)를 띄우는 자리다. 사용자가 막대를 닫으면 다음 재생까지 다시 열지 않는다.
 *          UI 가 없는 호스트(헤드리스)에서는 아무것도 하지 않는다. 게임 스레드에서만 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Client/Replay/ReplayBar.h"
#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ReplaySubsystem;
    class UISubsystem;

    /**
     * @class ReplayBarHostSubsystem
     * @brief 게임 인스턴스 하나의 재생 막대 호스트입니다(`game::findSubsystem<ReplayBarHostSubsystem>()`). 클라이언트 전용 부분이 세운다(`IGameInstanceClientHook`).
     * @details 반사는 개발 도구가 감시 값을 이름으로 찾게 하려는 것이다(`FUNCTION( Watch )`, `ReflectedDevEntrySubsystem`) — 형식 이름이 `kSubsystemName` 과 같아야 한다.
     */
    REFLECT()
    class SW_GAME_API ReplayBarHostSubsystem final : public GameInstanceSubsystem
    {
    public:
        REFLECT_BODY();

        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 재생 막대 화면
        static constexpr const utf8*              kSubsystemName   = "ReplayBarHostSubsystem";

        /** @param replay 막대가 부리는 리플레이 세션(같은 게임 범위에 먼저 선다) */
        explicit ReplayBarHostSubsystem( ReplaySubsystem& replay );
        ~ReplayBarHostSubsystem() override;
        ReplayBarHostSubsystem( const ReplayBarHostSubsystem& )            = delete;
        ReplayBarHostSubsystem& operator=( const ReplayBarHostSubsystem& ) = delete;

        const utf8* getSubsystemName() const override { return kSubsystemName; }
        /** @brief UI 가 있으면 프레임 갱신(`UISubsystem::onUpdateBeforeScreens`)에 겁니다. */
        SubsystemInitResult initializeSubsystem() override;
        /** @brief 막대를 닫고 프레임 갱신을 풉니다. */
        void shutdownSubsystem() override;

        FUNCTION( Watch = "Replay.BarOpen", Tooltip = "1 while the replay bar is open over a playing replay, else 0" )
        bool isBarOpen() const { return _bar.isOpen(); }

    private:
        /** @brief 프레임마다 재생 상태를 보고 막대를 열거나 맞추거나 닫습니다. */
        void update( RealSeconds unscaledDeltaTime );

    private:
        ReplaySubsystem& _replay;
        UISubsystem*     _pUI;
        ReplayBar        _bar;
        Subscription     _updateSubscription;
        uint8            _bShownForPlayback : 1; ///< 지금 재생에 막대를 한 번 열었다(사용자가 닫아도 같은 재생에서 다시 열지 않는다)
    };
} // namespace sw
