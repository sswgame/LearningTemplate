/**
 * @file IGameInstanceClientExtension.h
 * @brief 게임 인스턴스에 클라이언트 전용 부분(로딩 화면 · UI 전역 명령 · 기동 때 묻는 창)을 붙이는 자리입니다 — 게임 인스턴스는 UI 를 모르고 이 창구만 부릅니다.
 * @details 구현은 클라이언트 전용 소스(`Game/Framework/Client/Flow`)가 정적 등록으로 하나 건다. 전용 서버는 그 소스를 짓지 않아 창구가 없고, 게임 인스턴스는 로딩 화면 없이 선다.
 *          언리얼의 `UGameInstance` 가 로딩 화면 모듈(클라이언트에만 싣는 MoviePlayer · CommonLoadingScreen)을 몰라도 도는 갈림과 같다(기억).
 *          GameFramework 는 리로드하지 않는 공유 모듈이라 등록은 이미지 수명 동안 하나다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Registry/RegistrationList.h"

namespace sw
{
    class ScopedGameFeature;
    class GameSceneSubsystem;
    class ILoadingScreen;
    class ReplaySubsystem;
    class ScreenTransitionSubsystem;
    class SubsystemCollection;
    struct MinigameDef;

    /** @class IGameInstanceClientExtension @brief 게임 인스턴스의 클라이언트 전용 부분을 세우는 쪽입니다. */
    class SW_GAME_API IGameInstanceClientExtension
    {
    public:
        virtual ~IGameInstanceClientExtension() = default;

        /** @brief 게임 범위 @p gameScope 에 로딩 화면을 세우고 돌려줍니다(게임 인스턴스 생성자가 씬 흐름보다 먼저 부른다). */
        virtual ILoadingScreen* emplaceLoadingScreen( SubsystemCollection& gameScope ) = 0;
        /** @brief 게임 범위 @p gameScope 에 리플레이 재생 막대의 호스트를 세웁니다(게임 인스턴스 생성자가 리플레이 세션 @p replay 바로 뒤에 부른다). 재생이 시작되면 막대를 연다. */
        virtual void emplaceReplayBarHost( SubsystemCollection& gameScope, ReplaySubsystem& replay ) = 0;
        /** @brief UI 가 있으면 씬 흐름 @p flow 의 세션 명령(타이틀로)을 UI 전역 명령 표에 겁니다(`onInitialize` 뒤). 거둘 때는 `GameSceneSubsystem::unregisterSessionCommands`. */
        virtual void registerSessionCommands( GameSceneSubsystem& flow ) = 0;
        /** @brief 읽지 못한 통계 · 업적 파일이 있고(`PlayerStatsSubsystem::hasRefusedStats`) UI 가 있으면 버릴지 묻는 창을 엽니다(`onInitialize` 뒤). 버리기를 고르면 지금 값으로 덮어 쓴다. */
        virtual void offerRefusedStatsDiscard() = 0;
        /**
         * @brief 미니게임 @p definition 의 UI 테마(`MinigameDef::_uiTheme`)를 걸고 UI 문서(`MinigameDef::_listUI`)를 열고 "미니게임 나가기" 명령(`UIGlobalCommandRegistrySubsystem::kLeaveMinigame`)을 걸며, 닫기 · 풀기를 @p scope 의 되돌릴 일로 겁니다(`MinigameSubsystem` 가 켤 때). UI 가 없는 호스트(헤드리스)는 열 화면이 없어 true 다.
         * @return 테마가 목록에 없거나 문서를 열지 못하면 알리고 false 입니다(미니게임 켜기가 진다).
         */
        [[nodiscard]] virtual bool openMinigameUI( ScopedGameFeature& scope, const MinigameDef& definition ) = 0;

        /** @brief 등록된 창구입니다. 클라이언트 전용 소스가 없으면(전용 서버) nullptr 입니다. */
        [[nodiscard]] static IGameInstanceClientExtension* find();

        /** @brief 클라이언트 전용 소스가 정적 객체로 창구를 겁니다(이미지에 하나). 공통 틀 `StaticAutoRegister` 라 건 이미지가 내려가면 뗀다. */
        using AutoRegister = SubscribeAutoRegister<IGameInstanceClientExtension, IGameInstanceClientExtension*>;

    private:
        friend AutoRegister;

        /** @brief 창구를 걸고 그 걸기를 소유하는 구독을 돌려줍니다(정적 등록자가 든다). 이미 다른 창구가 걸려 있으면 공용 거절 로그를 남기고 빈 구독입니다(이미지에 하나다). */
        [[nodiscard]] static Subscription subscribe( IGameInstanceClientExtension* pExtension );
    };
} // namespace sw
