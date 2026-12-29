/**
 * @file MinigameSubsystem.h
 * @brief 게임 인스턴스의 미니게임 흐름입니다 — 미니게임 정의를 읽고 검사해 켜고(게임 기능 · 카탈로그 · 입력 문맥 · UI) 그 맵으로 들어가며, 나올 때 끄고 들어오기 전 씬으로 돌아가 결과를 넘깁니다.
 * @details 형제 `GameSceneSubsystem` · `RespawnFlow` 와 같은 줄의 게임 인스턴스 서브시스템이다. 용과 같이 · GTA · RDR2 의 가게 · 오락실 미니게임, 마리오 파티의 연속 미니게임,
 *          언리얼 Lyra 의 `ULyraExperienceManagerComponent`(Experience 를 올리고 내린다)와 같은 자리다. 형제 서브시스템(`OnlineSessionSubsystem`)처럼 늘 서고, 미니게임을 쓰지 않는 게임에서는 아무 일도 안 한다.
 *          게임 범위 기능(gamesettings `gameFeatures`)은 게임 인스턴스가 이 흐름보다 먼저 켜 둔다 — 미니게임 범위의 해제 검사는 그것이 켜진 채로 찍어 그 몫을 남은 것으로 세지 않는다.
 *          칸 스택(`MinigameStack`): `enter` 는 쌓고(미니게임 안의 미니게임 — 덮인 미니게임의 범위는 끄고 돌아올 때 씬 복원 전에 다시 켠다, 컴포넌트가 `beginPlay` 에서 서비스를 찾는다),
 *          `switchTo` 는 맨 위를 바꾼다(돌아올 자리를 그대로 두고 다음 씬 전환 미니게임으로 — 마리오 파티식). 깊이 한도는 엔진 설정 `_minigame._stackDepthLimit`(없으면 진입이 진다).
 *          켜기는 맵을 요청하기 전이다. 맵의 컴포넌트는 씬이 적용될 때(`beginPlay`, 맵 로드 완료 알림보다 앞) 기능 서비스 · 카탈로그를 찾는다. 진입은 원자적이라 지면 덮었던 미니게임을 다시 켠다.
 *          들어가기: `SceneSwitch` 는 들어갈 때의 활성 씬을 돌아올 자리(씬 경로 + `GameStateSnapshot` 목적 `Snapshot`)로 찍고 맵을 바꾼다. 찍기 직전에 자동 저장을 한 번 맡긴다.
 *          저장: 정의가 허락하면(`MinigameDef::_bSaveAllowed`) 세이브가 칸 스택(미니게임 이름 · 덮인 씬의 세이브 봉투)을 머리에 담고, 불러오면 그 미니게임을 켠 뒤 그 맵을 열어 되살린다
 *          (`travelToSavedMinigame` — 언리얼이 세이브의 맵으로 `OpenLevel` 할 때 URL 로 경험 · 게임 모드를 함께 싣는 자리). 막는 미니게임의 칸은 있는 동안 저장을 막는다(`SaveBlockList` 까닭 `minigame`).
 *          나올 때 그 씬을 연 뒤 복원하고 결과(`MinigameResult`)를 넘긴다. 돌아올 씬이 없으면(첫 진입이 미니게임 — `gv_firstMinigame`) gamesettings 입구 씬으로 간다.
 *          넷 세션이 열린 인스턴스에서 씬 전환 진입은 오류로 거절한다(세션의 모든 피어가 같은 씬을 돌아야 한다 — 세션 이동 갈래는 돌아올 자리 형식에 더할 자리만 둔다).
 *          `SubLevel` 은 들어갈 때의 활성 씬에 맵을 하위 레벨(이름 = 미니게임 이름)로 더하고 나올 때 뺀다. 자리는 진입을 건 사물(트리거)의 변환이다 — 언리얼 레벨 인스턴스 액터 자리,
 *          얹을 자리 없이는 들어가지 않는다(원점에 엉뚱하게 얹히지 않게). 바탕 틱은 멈추지 않는다 — 미니게임 입력은 `inputContexts` 레이어가 위에서 가린다.
 *          넷 세션에서 `SubLevel` 은 서버가 들어가고 클라이언트는 본다 — 서버의 목록(`MinigameReplicationServer.h`)을 받아 기능 · 카탈로그를 켜고 같은 하위 레벨을 세우되 입력 문맥 · UI 는 열지 않으며, 칸 스택에 들지 않는다.
 *          장치 밖 씬 이동(세이브 불러오기 · 타이틀로 · 시나리오의 씬 열기)이 오면 칸 스택과 미니게임 범위를 비운다 — 씬 매니저의 받아들임 알림으로 이 흐름이 요청하지 않은 게임 이동을 듣는다.
 *          월드가 플레이를 시작할 때 활성 씬이 씬 전환 미니게임의 맵이면(에디터가 미니게임 맵을 편집하다 플레이 · 모듈 리로드 뒤 다시 시작) 그 미니게임 안으로 시작하고, 멈추면 비운다 —
 *          언리얼 Lyra 가 월드 설정의 기본 경험으로 에디터 플레이를 여는 자리다. 실행 전역 변수로 들어간 것과 같은 칸(돌아올 씬 없음)이다.
 *          진입: 개발 명령 `minigame.enter <이름> [얹을 사물]` · `minigame.switch <이름>` · `minigame.leave [결과]` · `minigame.quit`, 사물의 `MinigameTriggerComponent`(틱 뒤에 맡기고 `update` 가
 *          틱 밖에서 처리. 스냅숏은 씬을 도는 동안 찍지 않는다), 실행 전역 변수 `-gv_firstMinigame=<이름>`(첫 씬 `gv_firstScene` 보다 위, `enterFirstMinigame`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/TaskFuture.h"

#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Scene/SubLevelSnapshot.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameDef.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameReplicationClient.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameReplicationServer.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AutosaveController;
    class ScopedGameFeature;
    class GameObject;
    class IGameStateHost;
    struct SaveBody;
    class Scene;
    struct SceneHandle;
    class SubsystemCollection;
    struct GamePack;
    enum class SceneLoadType : uint8; // Engine/World/Scene/SceneSubsystem.h

    /**
     * @class MinigameSubsystem
     * @brief 게임 인스턴스 서브시스템입니다(`GameInstanceSubsystem::findSubsystem<MinigameSubsystem>()`). 게임 스레드에서만 부릅니다.
     * @details 반사는 개발 도구가 감시 값을 이름으로 찾게 하려는 것이다(`PROPERTY( Watch )`, `ReflectedDevEntrySubsystem`). 형식 이름이 `kSubsystemName` 과 같아야 한다.
     */
    REFLECT()
    class SW_GAME_API MinigameSubsystem final : public GameInstanceSubsystem
    {
    public:
        REFLECT_BODY();

        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived(); ///< 키에 싣지 않는다: 미니게임 스택은 키를 찍은 판 안에서 바뀌지 않는다
        SW_SUBSYSTEM_NAME( "MinigameSubsystem", MemoryTag::Game );

        /** @brief 플레이어가 그만두고 나온 결과의 이름입니다(`requestQuit`). */
        static constexpr const utf8* kQuitResult = "quit";

        /** @brief 오브젝트 매니저가 선 활성 씬입니다(미니게임이 들어가고 나오는 씬). 없으면 nullptr 입니다. 개발 명령(GameFrameworkDev)도 같은 기준으로 고른다. */
        static Scene* findActivePlayScene();

        /** @brief 미니게임이 끝나 결과를 넘길 때 부르는 함수 목록입니다(돌아올 자리를 복원한 뒤). */
        using FinishedDelegate = MulticastDelegate<void( const MinigameResult& result )>;

        /** @brief @p gameScope 는 기능이 서비스를 거는 게임 범위, @p packConfig 는 미니게임 · 카탈로그 경로의 팩 설정, @p owner 는 돌아올 씬을 찍고 복원하는 인스턴스입니다. 셋 다 이 서브시스템보다 오래 산다. */
        MinigameSubsystem( SubsystemCollection& gameScope, const GamePack& packConfig, IGameStateHost& owner );
        ~MinigameSubsystem() override;

        MinigameSubsystem( const MinigameSubsystem& )            = delete;
        MinigameSubsystem& operator=( const MinigameSubsystem& ) = delete;

        /** @brief 씬 로드 받아들임 알림을 겁니다 — 장치 밖 씬 이동을 듣는다. 씬 매니저가 없는 범위(테스트)에서는 걸지 않는다. */
        SubsystemInitResult initializeSubsystem() override;
        /** @brief 미니게임을 끄고 기다리던 진입 · 칸 스택을 잊습니다 — 게임 인스턴스 종료(`onShutdown` 뒤)가 부른다. */
        void shutdownSubsystem() override;

        /**
         * @brief 미니게임 @p name 을 맨 위에 쌓아 들어갑니다(켜진 미니게임이 있으면 그 범위를 끄고 덮는다).
         * @param placement `SubLevel` 을 얹을 자리(진입을 건 사물의 변환). `SubLevel` 은 반드시 있어야 하고, `SceneSwitch` 는 보지 않는다.
         *        매치형(`MinigameDef::isMatch`)이면 들어가지 않고 매칭 창구(`IMinigameMatchmaking`)로 줄을 선다 — 배정되면 창구가 `enterMatch` 한다. 첫 씬을 매치로 띄우는 전용 서버만 바로 들어간다.
         * @return 못 읽거나 검사에서 지거나, 매치형인데 매칭 창구가 없거나, 넷 세션이 열렸는데 `SceneSwitch` 이거나, `SubLevel` 인데 활성 씬 · 자리가 없거나, 맨 위와 같은 미니게임이거나, 깊이 한도에 닿았거나,
         *         다른 진입 · 나가기가 맵을 기다리는 중이면 알리고 false 입니다. 찍기 · 켜기 · 맵 · 하위 레벨 요청이 져도 false 이고, 그때는 덮었던 미니게임을 다시 켠다(원자적).
         */
        [[nodiscard]] bool enter( string_view name, const optional<SubLevelPlacement>& placement = nullopt );
        /**
         * @brief 배정받은 매치 @p matchID 의 매치형 미니게임 @p name 에 들어갑니다 — 매칭 창구(`IMinigameMatchmaking`)가 매치 세션으로 옮긴 뒤 부릅니다.
         * @details 매치형은 이 길로만 들어간다(`enter` 는 줄을 설 뿐이다). 매치 세션은 방금 옮겨 온 것이라 씬을 바꿔도 허브 세션을 가르지 않는다 — 넷 세션 거절을 보지 않는다.
         * @return 매치형이 아니거나, 매치 번호가 없거나, 이미 매치에 있거나, 다른 진입 · 나가기가 맵을 기다리는 중이거나 들어가지 못하면 알리고 false 입니다.
         */
        [[nodiscard]] bool enterMatch( string_view name, uint64 matchID );
        /** @brief 이름 @p name 이 매치형 미니게임이면 true 입니다(정의를 읽는다 — 못 읽으면 알리고 false). */
        [[nodiscard]] bool isMatchMinigame( string_view name ) const;
        /**
         * @brief 맨 위 미니게임을 @p name 으로 바꿉니다 — 돌아올 자리는 그대로다(마리오 파티식 연속). 칸이 없으면 `enter` 와 같다.
         * @return 맨 위나 새 것이 `SubLevel` 이면(얹은 씬이 바뀌는 교체는 나간 뒤 들어간다) 알리고 false 입니다. 나머지 거절은 `enter` 와 같고, 지면 앞 미니게임을 다시 켠다(원자적).
         */
        [[nodiscard]] FUNCTION( DevCommand = "minigame.switch", Tooltip = "Replace the top scene-switch minigame and keep its scene to return to" )
        bool switchTo( string_view name );
        /**
         * @brief 맨 위 미니게임을 끄고 그 돌아올 자리로 갑니다 — 하위 레벨이면 빼고, 씬 전환이면 찍은 씬을 열어 복원하며, 돌아올 씬이 없으면 입구 씬으로 간다.
         *        덮였던 미니게임은 씬 복원 전에 다시 켜고, 결과(@p resultName)는 복원 뒤에 `onFinished` 로 넘긴다.
         * @return 칸이 없거나, 다른 진입 · 나가기가 맵을 기다리는 중이거나, 씬 요청이 거절되면 알리고 false 입니다(거절이면 칸은 그대로다).
         */
        [[nodiscard]] bool leave( const hashed_string& resultName = hashed_string{}, vector<MinigameResultValue> listValue = {} );
        /** @brief 세이브 봉투의 머리에 실을 칸 스택을 씁니다(`MinigameStack::writeSaveState`). 미니게임 밖이면 빈 바이트입니다. 쓰지 못하면 false 입니다. */
        [[nodiscard]] bool writeSaveState( vector<uint8>& outBytes ) const { return _stack.writeSaveState( outBytes ); }
        /** @brief 지금 켜진 칸이 세이브의 @p listFrame 과 같고 기다리는 맵이 없으면 true 입니다 — 씬을 다시 열지 않고 되살린다. */
        bool isInSavedMinigame( const vector<MinigameSavedFrame>& listFrame ) const;
        /** @brief 같은 미니게임 안에서 세이브를 되살린 뒤 칸의 돌아올 자리를 세이브의 것으로 바꿉니다(`isInSavedMinigame` 인 목록만). */
        void applySavedMinigame( vector<MinigameSavedFrame> listFrame );
        /**
         * @brief 세이브의 칸 스택(@p listFrame, 비지 않는다)으로 바꾸고 맨 위 미니게임을 켠 뒤 세이브의 씬 @p scenePath 를 엽니다. 씬이 선 뒤(졌으면 nullptr) @p onLoaded 를 부릅니다.
         * @param onActivated 그 씬이 활성이 된 자리(내용이 시작하기 앞)에서 세이브를 되살릴 함수입니다(`GameSceneSubsystem::SceneActivatedFunction`).
         * @return 정의를 읽지 못하거나 검사 · 깊이 한도 · 넷 세션에 걸리거나, 다른 진입 · 나가기가 맵을 기다리거나, 켜기 · 씬 요청이 지면 알리고 false 입니다 — 지금 칸은 그대로다.
         */
        [[nodiscard]] bool travelToSavedMinigame( vector<MinigameSavedFrame> listFrame, const string& scenePath, const Delegate<void( Scene* pScene )>& onLoaded,
                                                  uint32 sessionTravel, const Delegate<void( Scene& scene )>& onActivated );
        /** @brief @p scenePath 를 이 흐름의 요청으로 맡깁니다 — 칸 스택을 둔 채 씬을 다시 연다(받아들임 알림이 장치 밖 이동으로 보지 않게). @p onActivated 는 `GameSceneSubsystem::requestSceneLoad` 로 그대로 넘긴다. */
        [[nodiscard]] bool requestScene( const string& scenePath, const Delegate<void( Scene* pScene )>& onLoaded, uint32 sessionTravel, const Delegate<void( Scene& scene )>& onActivated = {} );
        /**
         * @brief 틱 뒤 작업(디렉터의 `MatchGameModeComponent::finishMatch`)에서 나가기를 맡깁니다 — 다음 `update`(틱 밖)가 `leave` 합니다. 맡긴 나가기가 이미 있으면 경고하고 이것을 버립니다.
         * @details 하위 레벨 나가기는 그 자리에서 하위 레벨을 빼므로 그 안 디렉터의 규칙 중에 부르면 자기를 지운다 — 진입(`requestEnter`)과 같은 줄로 미룬다.
         *          결과 값은 맨 위 미니게임의 열린 디렉터들이 모은 것이다. 스스로 끝난 판과 그만두기가 같은 값을 낸다 — 판을 끝낸 디렉터 곁의 다른 디렉터(농장)가 번 것도 싣는다. 칸이 없으면 오류를 남기고 맡기지 않는다.
         */
        void requestLeave( const hashed_string& resultName );
        /** @brief @p object 가 돌아올 자리 @p returnPoint 의 칸(미니게임) 안에 있으면 true 입니다 — 하위 레벨 칸이면 그 하위 레벨의 오브젝트만, 씬 전환 칸이면 활성 씬의 것 모두. */
        [[nodiscard]] static bool isInMinigame( const MinigameReturnPoint& returnPoint, const GameObject& object );
        /**
         * @brief 플레이어가 맨 위 미니게임을 그만두게 합니다 — 그 미니게임의 열린 디렉터들이 모은 값(`IMinigameResultSource::collectMinigameResult`)을 결과 `kQuitResult` 로 맡긴다(`requestLeave`).
         * @details 스스로 끝나지 않는 미니게임(농장 · 도시 · 공원)의 나가기다 — 일시정지 메뉴의 "미니게임 나가기"(UI 전역 명령 `LeaveMinigame`)와 개발 명령 `minigame.quit` 가 부른다.
         *          칸이 없거나 다른 진입 · 나가기가 맵을 기다리는 중이면 알리고 아무 일도 하지 않습니다.
         */
        FUNCTION( DevCommand = "minigame.quit", Tooltip = "Quit the top minigame like the pause menu's Leave Minigame - its game modes hand over their result values with the result 'quit'" )
        void requestQuit();
        /**
         * @brief 틱 뒤 작업(트리거)에서 진입을 맡깁니다 — 다음 `update`(틱 밖)가 `enter` 합니다. 이미 맡긴 것이 있으면 경고하고 이것을 버립니다.
         * @details 씬 전환의 스냅숏은 씬을 도는 동안 찍지 않는다(자동 저장과 같은 자리 — `GameInstance::update`).
         */
        void requestEnter( string_view name, const optional<SubLevelPlacement>& placement );
        /**
         * @brief 미니게임 @p name 의 맵이 쓸 파일을 들어가기 전에 미리 읽습니다(`SceneSubsystem::preloadScene` — 링크 · 다른 미니게임의 것과 함께 들고, 들어가면 로드가 이어받는다). 게임 상태는 바꾸지 않는다.
         * @return 정의를 읽었으면 true 입니다(쿠킹 전 Dev 실행은 프리로드 목록이 없어 읽을 것이 없다). 정의를 읽지 못했거나 씬 매니저가 없으면 false 입니다.
         */
        [[nodiscard]] bool preload( string_view name );
        /** @brief 켜진 범위의 다시 읽힌 카탈로그를 새 판으로 걸고(`ScopedGameFeature::rebindReloadedCatalogs`) 맡긴 나가기 · 진입을 처리합니다 — `GameInstance::update` 앞머리(틱 밖)가 부른다. */
        void update();
        /**
         * @brief 실행 전역 변수 `gv_firstMinigame` 가 있으면 그 미니게임으로 들어갑니다 — 게임 인스턴스의 첫 씬 자리(`GameInstance::startFirstScene`)가 부른다.
         * @return 변수가 있으면(들어가기가 졌어도 — 다른 씬으로 대신하지 않는다) true, 비었으면 false 입니다.
         */
        bool enterFirstMinigame();

        /** @brief 넘기지 못한 결과를 되살린 세이브의 것으로 바꿉니다(지금 것은 그 진행이 번 것이 아니다). `SaveGameSubsystem` 가 부릅니다. */
        void setPendingResults( vector<MinigameStack::PendingResult> listResult ) { _stack.setResults( std::move( listResult ) ); }
        /** @brief 미니게임이 끝날 때(돌아올 자리를 복원한 뒤) 결과를 받는 함수 목록입니다. 구독은 돌려받은 `Subscription` 이 풉니다. */
        FinishedDelegate& onFinished() { return _onFinished; }

        /**
         * @brief 이 피어의 월드에 서버가 들어간 하위 레벨이 모두 섰으면 true 입니다 — 서버 · 혼자 하는 게임은 늘 true 다.
         * @details 늦게 들어온 클라이언트가 바닥이 없는 곳에서 예측을 시작하지 않게, 자기 폰의 예측을 시작하는 쪽이 본다(언리얼은 보임을 알린 뒤에 그 레벨을 쓴다). 서버가 아직 짓지 않은 것은 기다리지 않는다.
         */
        [[nodiscard]] bool isServerWorldReady() const;
        /** @brief 서버의 하위 레벨 미니게임을 보고 있으면 true 입니다(클라이언트) — 그 안의 디렉터는 이 피어의 판을 끝내지 않는다. */
        bool isObserving() const { return _listObserved.empty() == false; }
        /** @brief 켜진(맨 위) 미니게임입니다. 없거나, 덮인 것을 다시 켜지 못했거나, 서버의 것을 보고 있으면 nullptr 입니다. */
        const MinigameDef* findActiveDefinition() const;
        /**
         * @brief 켜진 매치형 미니게임의 지금 점수입니다(정의의 `_matchScore` — 열린 디렉터들이 모은 값). 매치형이 아니거나 디렉터가 내지 않으면 nullopt 입니다.
         * @details 매치 서버가 판이 끝날 때 정의의 순위표(`_matchBoard`)에 낸다 — 클라이언트의 결과는 순위표에 가지 않는다.
         */
        optional<int64> findMatchScore() const;
        /** @brief 칸 스택입니다(읽기). */
        const MinigameStack& getStack() const { return _stack; }
        /** @brief 쌓인 칸 수입니다(켜진 미니게임 + 덮인 미니게임). */
        FUNCTION( Watch = "Minigame.Depth", Tooltip = "Stacked minigames (the active one and the ones it covers)" )
        uint32 getDepth() const { return _stack.getDepth(); }
        /** @brief 켜진 미니게임 이름입니다. 없거나 맵을 기다리는 중이면 `none` 입니다. */
        FUNCTION( Watch = "Minigame.Active", Tooltip = "Name of the active (top) minigame; none without one (also while it waits for its map)" )
        string describeActive() const;
        /** @brief 켰고 미니게임 맵이 서기를 기다리는 중이면 true 입니다. */
        bool isEntering() const { return _awaitedLoad != 0 && isLeaving() == false; }
        /** @brief 나가며 돌아갈 씬이 서기를 기다리는 중이면 true 입니다. */
        bool isLeaving() const { return _pReturning != nullptr; }
        /** @brief 마지막으로 넘긴 결과 이름입니다. 넘긴 결과가 없으면 `none`, 결과 없이 나왔으면 빈 글입니다. */
        FUNCTION( Watch = "Minigame.LastResult", Tooltip = "Result handed over by the last finished minigame (after its scene was restored); none before one finished" )
        string describeLastResult() const { return _lastResult._minigame.empty() ? string( "none" ) : string( _lastResult._resultName.c_str() ); }

        /** @brief 팩 @p packConfig 의 게임이 싣는 팩들의 미니게임 정의(`MinigameCatalog`)에서 @p name 을 찾아 사본을 줍니다(참조는 보지 않는다). 실패하면 이유를 알리고 false 입니다 — 인스턴스 없이도 쓴다(넷 시뮬레이션). */
        [[nodiscard]] static bool loadDefinitionFile( const GamePack& packConfig, string_view name, MinigameDef& outDefinition );
        /**
         * @brief 팩 @p packRoot 의 게임이 싣는 미니게임 가운데 맵(`_map`)이 씬 @p sceneID 인 것의 이름입니다. 미니게임 전용 데이터(매니페스트의 `owner`)를 고를 때 쓴다(에디터 미리보기).
         * @details 씬이 든 폴더 이름으로 소유를 짐작하지 않는다. 그 씬을 맵으로 적은 미니게임이 없거나 둘 이상이면 빈 글이다(팩 공용 데이터를 본다).
         */
        [[nodiscard]] static string findMinigameOfMap( string_view packRoot, string_view sceneID );
        /**
         * @brief 팩의 미니게임 정의 가운데 허브 입구 자리(`portalSlot`)를 적은 것을 자리 순으로 @p outListPortal 에 모읍니다(먼저 비운다) — `MinigamePortalSpawnerComponent` 가 부른다.
         * @details 정의마다 들어갈 때와 같은 검사를 한다. 검사에서 진 정의는 오류를 남기고 빼며, 나머지 입구는 그대로 선다. 정의 파일 하나라도 읽지 못하거나 두 팩의 이름 · 자리가 겹치면 입구가 없다.
         */
        void collectPortals( vector<MinigameDef>& outListPortal ) const;
        /** @brief 하위 레벨을 사물 @p anchor 의 변환(위치는 절대, 월드 원점을 더한다)에 얹는 자리입니다. 트리거 · 개발 명령이 쓴다. 장면 컴포넌트가 없으면 nullopt 입니다. */
        static optional<SubLevelPlacement> makeAnchorPlacement( const GameObject& anchor );

    private:
        friend struct MinigameSubsystemTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 나가며 돌아갈 씬을 기다리는 동안 쥐는 것입니다 — 나간 칸(찍은 씬 · 저장 막기를 복원까지 쥔다)과 넘길 결과. */
        struct PendingReturn
        {
            MinigameFrame  _frame;              ///< 나간 칸
            MinigameResult _result;             ///< 복원 뒤에 넘길 결과
            string         _scenePath;          ///< 돌아갈 씬
            bool           _bRestored{ false }; ///< 돌아간 씬이 활성이 된 자리에서 찍은 씬을 되살렸다(`restoreReturnScene`) — 끝 알림(`onReturnLoaded`)이 읽는다
        };

        /** @brief 미니게임을 켜는 피어의 몫입니다. */
        ENUM()
        enum class ActivationRole : uint8
        {
            Player,   ///< 이 피어의 플레이어가 들었다 — 기능 · 카탈로그 · 입력 문맥 · UI
            Observer, ///< 서버의 것을 본다 — 기능 · 카탈로그만
        };

        /** @brief 클라이언트 — 서버가 들어간 하위 레벨 하나를 이 피어에 세운 것입니다(아래부터 위로, 맨 위만 켜져 있다). */
        struct ObservedMinigame
        {
            optional<MinigameDef> _definition;            ///< 이 피어가 켤 수 있는 하위 레벨 정의. 쓸 수 없는 항목(없는 이름 · 씬 전환 · 매치)은 비어 있어 덮인 뒤에도 켜지지 않는다
            string                _scenePath;             ///< 얹은 바탕 씬(에셋 id)
            uint32                _entryID{ 0 };          ///< 서버의 항목 번호
            uint8                 _bAnswered{ SW_FALSE }; ///< 서버에 준비를 알렸다
            uint8                 _bFailed{ SW_FALSE };   ///< 세우지 못했다 — 서버의 목록에서 빠질 때까지 다시 시도하지 않는다
        };

        /** @brief 활성 씬의 넷 링크에 맞춰 복제 처리기를 세우고 돌립니다. 링크가 없으면 거둡니다. */
        void updateReplication();
        /** @brief 처리기를 떼고 보던 것을 거둡니다. 두 번 불러도 됩니다. */
        void stopReplication();
        /** @brief 복제할 세션이 없다 — 준비를 기다리던 칸의 하위 레벨을 바로 짓게 합니다. */
        void releaseHeldBuilds( Scene* pScene );
        /** @brief 서버 — 칸 스택의 하위 레벨을 목록에 맞추고, 모두 준비된 것의 짓기를 시작합니다. */
        void updateServerEntries( Scene& scene );
        /** @brief 클라이언트 — 받은 목록에 맞춰 세우고 거두며, 준비를 알립니다. */
        void updateObserved( Scene& scene );
        void enterObserved( Scene& scene, const MinigameNetEntry& entry );
        /** @brief 보던 것을 @p count 개만 남기고 위에서부터 거둡니다. 다 거두면 자기 칸을 다시 켭니다. */
        void leaveObserved( size_t count );
        /** @brief 보는 것 가운데 맨 위를 켭니다(켤 수 없으면 켜지 않은 채 둔다 — 까닭은 남겼다). */
        void activateObservedTop();

        /**
         * @brief @p scenePath 를 이 흐름의 요청으로 맡기고, 그 로드를 아직 기다리고 있을 때 끝나면 @p pHandler 를 부릅니다. @p onLoaded 는 그 로드가 끝나면 늘 부릅니다(졌거나 밀려났으면 nullptr).
         * @param onActivated 묶여 있으면 그 씬이 활성이 된 자리(내용이 시작하기 앞)에서 부른다(`GameSceneSubsystem::SceneActivatedFunction`).
         * @return 요청이 지면 false 입니다.
         */
        [[nodiscard]] bool requestAwaitedScene( const string& scenePath, void ( MinigameSubsystem::*pHandler )( Scene* pScene ), const Delegate<void( Scene* pScene )>& onLoaded = {}, uint32 sessionTravel = 0,
                                                const Delegate<void( Scene& scene )>& onActivated = {} );
        /** @brief 진입한 미니게임 맵이 섰습니다(`requestAwaitedScene`). @p pScene 이 nullptr 이면 실패로 알리고 그 칸을 꺼낸다. */
        void onMapLoaded( Scene* pScene );
        /** @brief 세이브의 미니게임 맵이 섰습니다(`travelToSavedMinigame`). 졌으면 바꾸기 전 칸 스택을 되돌립니다. */
        void onSavedMapLoaded( Scene* pScene );
        /**
         * @brief 나가며 돌아갈 씬이 활성이 됐습니다(그 내용이 시작하기 앞) — 찍어 둔 씬이 있으면 여기서 되살리고 결과를 `PendingReturn::_bRestored` 에 적습니다.
         * @details 끝 알림(`onReturnLoaded`)에서 되살리면 문서 내용이 시작해 한 프레임 돈 뒤 지워지고 되살린 내용이 또 시작한다(게임 모드 시작 · 내비메시 굽기가 두 번). 물린 나가기 · 입구 씬은 손대지 않는다.
         */
        void restoreReturnScene( Scene& scene );
        /** @brief 나가며 돌아갈 씬(찍은 씬 또는 입구)이 섰습니다. 찍어 둔 씬의 복원 결과(`restoreReturnScene`)를 알리고 결과를 넘깁니다. */
        void onReturnLoaded( Scene* pScene );
        /** @brief 씬 로드 받아들임 알림입니다. 이 흐름이 요청하지 않은 게임 이동이면 칸 스택과 미니게임을 비웁니다(`clearForOutsideTravel`). */
        void onSceneLoadRequested( const string& scenePath, SceneLoadType type, const TaskFuture<SceneHandle>& future );
        /** @brief 월드의 플레이가 시작(활성 씬의 `beginPlay` 앞) · 끝(`endPlay` 뒤)났습니다. 시작이면 활성 씬의 맵을 가진 미니게임을 켜고, 끝이면 모두 비웁니다. */
        void onWorldPlayChanged( bool bPlaying );
        /** @brief 활성 씬이 씬 전환 미니게임 하나의 맵이면 그 미니게임을 칸(돌아올 씬 없음)으로 켭니다. 여러 미니게임의 맵이면 경고하고 켜지 않습니다. */
        void enterMinigameOfActiveScene();
        /** @brief 장치 밖 씬 이동: 기다리던 진입 · 나가기, 칸 스택, 켜진 미니게임을 모두 버린다(이동이 이미 들어왔으므로 맵은 바꾸지 않는다). */
        void clearForOutsideTravel( const string& scenePath );
        /** @brief @p name 의 정의를 찾고 참조를 봅니다. 지면 알리고 false 입니다. */
        [[nodiscard]] bool loadDefinition( string_view name, MinigameDef& outDefinition ) const;
        /** @brief 정의의 참조(게임 기능 · 맵 · UI)와 입력 문맥을 봅니다. 지면 알리고 false 입니다. */
        [[nodiscard]] bool validateDefinition( const MinigameDef& definition ) const;
        /** @brief 엔진 설정의 쌓기 깊이 한도를 보고 하나 더 쌓을 수 있으면 true 입니다. 한도가 없거나 닿았으면 알리고 false 입니다. */
        [[nodiscard]] bool validateDepth( string_view name ) const;
        /** @brief 검사를 마친 정의로 들어갑니다(`enter` · `enterMatch` 의 공통 몸) — 켜고, 돌아올 자리를 만들고, 맵을 요청한다. 지면 덮었던 미니게임을 다시 켠다(원자적). */
        [[nodiscard]] bool enterDefinition( MinigameDef definition, const optional<SubLevelPlacement>& placement );
        /** @brief @p definition 을 켭니다 — 게임 기능(적은 순서) → 카탈로그 맞춤 → 입력 문맥 → UI. 하나라도 지면 그때까지 건 것을 거두고(해제 검사 포함) nullptr 입니다. */
        [[nodiscard]] unique_ptr<ScopedGameFeature> activate( const MinigameDef& definition, ActivationRole role );
        /** @brief 씬 전환 칸의 돌아올 자리를 만듭니다 — 활성 씬이 있으면 찍고(저장을 허락하는 미니게임이면 세이브 봉투도) 자동 저장을 한 번 맡긴다, 없으면 입구 씬. 찍지 못하면 알리고 false 입니다. */
        [[nodiscard]] bool tryMakeSceneReturn( const MinigameDef& definition, MinigameReturnPoint& outReturnPoint );
        /**
         * @brief 들어가기 직전의 자동 저장을 맡깁니다. 덮인 씬의 세이브 본문 @p pSceneSave 를 찍었으면 바깥 칸 스택으로 감싸 맡기고, 없으면(nullptr) 자동 저장이 찍는다.
         * @details 두 봉투는 같은 틱 · 같은 목적이라 칸 스택만 다르다 — 본문 하나를 두 번 감싼다(`GameStateSnapshot::wrapSaveEnvelope`).
         */
        void saveBeforeEntering( AutosaveController& autosave, const hashed_string& label, const SaveBody* pSceneSave ) const;
        /** @brief 맨 위 칸의 미니게임을 켭니다(덮였다 돌아올 때 · 진입이 져 되돌릴 때). 칸이 없으면 할 일이 없다. 켜지 못하면 알리고 켜진 미니게임 없이 둔다. */
        void activateTop();
        /** @brief 켜진 미니게임의 범위를 끕니다(칸은 그대로 둔다). 없으면 할 일이 없다. */
        void deactivateScope();
        /** @brief 맨 위 칸을 결과 없이 버리고(범위를 끄고 저장 막기를 푼다) 덮였던 미니게임을 다시 켭니다 — 진입이 진 뒤의 되돌리기입니다. */
        void discardTop();
        /** @brief 맨 위 미니게임의 하위 레벨을 읽지 · 짓지 못했으면(`SubLevelState::Failed`) 오류를 남기고 진입을 되돌립니다. */
        void discardTopIfSubLevelFailed();
        /** @brief 하위 레벨 @p returnPoint 를 바탕 씬이 아직 활성이면 뺍니다. */
        static void removeSubLevel( const MinigameSubLevelReturn& returnPoint );
        /** @brief 맨 위 미니게임의 열린 디렉터들이 모은 결과 값입니다 — 하위 레벨이면 그 하위 레벨의 디렉터만, 씬 전환이면 활성 씬의 디렉터 모두. */
        void collectDirectorResults( vector<MinigameResultValue>& outListValue ) const;
        /** @brief 결과를 넘깁니다(`onFinished`). */
        void deliverResult( const MinigameResult& result );
        /** @brief 활성 씬에서 받을 결과가 남았고 씬이 바뀌는 중이 아니면 넘깁니다. 이동 중에 넘기면 곧 버릴 씬이 받는다. */
        void deliverPendingResults();
        /** @brief 칸 @p frame 을 나가면 돌아갈 씬입니다. 없으면 빈 글입니다. */
        static string findReturnScene( const MinigameFrame& frame );
        /** @brief 다른 진입 · 나가기가 맵을 기다리는 중이면 @p name 의 요청을 거절한다고 알리고 true 입니다. */
        bool rejectIfLoadPending( string_view name ) const;
        /** @brief 입력 맵 레이어를 모든 사용자의 스택에 넣어 켜고(`InputSubsystem::pushSharedLayer`) 범위가 그 구독을 들어 끌 때 뺍니다. 없는 레이어 · 입력 서비스가 없는 호스트에 적은 레이어는 오류입니다. */
        [[nodiscard]] static bool pushInputLayers( ScopedGameFeature& scope, const MinigameDef& definition );
        /** @brief 로컬 멀티 미니게임이면 입력 사용자를 열고 끌 때 닫습니다(레이어를 넣은 뒤 — 사용자마다의 맵이 그 레이어를 베낀다). 입력 서비스가 없는 호스트(전용 서버)는 할 일이 없다. */
        [[nodiscard]] static bool openLocalUsers( ScopedGameFeature& scope, const MinigameDef& definition );
        /**
         * @brief @p definition 이 지금 인스턴스에서 들어갈 수 있는 방식인지 봅니다 — 넷 세션이 열렸으면(@p bNetSessionActive) 씬 전환은 거절한다(폴백 없음). 씬이 서기 전 첫 진입은 세션을 가르지 않아 열린 것으로 치지 않는다.
         * @return 거절이면 알리고 false 입니다.
         */
        [[nodiscard]] static bool validateEntry( const MinigameDef& definition, bool bNetSessionActive );

    private:
        SubsystemCollection&          _gameScope;            ///< 기능이 서비스를 거는 게임 범위
        const GamePack&               _gamePack;             ///< 미니게임 · 카탈로그 경로의 팩 설정
        IGameStateHost&               _owner;                ///< 돌아올 씬을 찍고 복원하는 인스턴스
        MinigameStack                 _stack;                ///< 칸 스택 — 맨 위만 켜져 있다
        unique_ptr<ScopedGameFeature> _pActive;              ///< 맨 위 칸의 범위(없으면 nullptr)
        unique_ptr<PendingReturn>     _pReturning;           ///< 나가며 돌아갈 씬을 기다리는 중이면 그 자리와 결과(없으면 nullptr)
        unique_ptr<MinigameStack>     _pPreviousStack;       ///< 세이브의 미니게임 맵을 기다리는 중이면 바꾸기 전 칸 스택(없으면 nullptr) — 맵이 서지 않으면 되돌린다
        string                        _pendingEnter;         ///< 틱 뒤 작업에서 맡긴 진입(`requestEnter`) — 비었으면 없음
        optional<SubLevelPlacement>   _pendingPlacement;     ///< 맡긴 진입의 얹을 자리
        optional<MinigameResult>      _pendingLeave;         ///< 틱 뒤 작업에서 맡긴 나가기(`requestLeave` — 이름 칸은 비워 두고 `leave` 가 채운다). 없으면 nullopt
        FinishedDelegate              _onFinished;           ///< 결과를 받는 함수 목록
        MinigameResult                _lastResult;           ///< 마지막으로 넘긴 결과
        Subscription                  _sceneLoadRequested;   ///< 씬 로드 받아들임 알림의 구독(초기화가 걸고 종료가 푼다)
        Subscription                  _worldPlayChanged;     ///< 월드 플레이 알림의 구독(초기화가 걸고 종료가 푼다)
        MinigameReplicationServer     _replicationServer;    ///< 서버 역할의 처리기
        MinigameReplicationClient     _replicationClient;    ///< 클라이언트 역할의 처리기
        Subscription                  _replicationHandler;   ///< 라우터에 단 처리기의 등록(처리기보다 뒤에 선언 — 먼저 풀린다). 세션이 닫히면 꺼진다
        vector<ObservedMinigame>      _listObserved;         ///< 클라이언트 — 보고 있는 하위 레벨(아래부터 위로)
        NetPeerRole                   _replicationRole;      ///< `_replicationHandler` 의 역할
        uint32                        _lastLoad;             ///< 마지막으로 맡긴 로드의 번호(`requestAwaitedScene`)
        uint32                        _awaitedLoad;          ///< 끝을 기다리는 로드의 번호(0 이면 없음 — 하나만 기다린다, 겹친 진입은 거절한다)
        uint8                         _bRequestingScene : 1; ///< 이 흐름이 씬 로드를 요청하는 동안 1(받아들임 알림이 동기로 온다)
        // 끈 범위들이 남긴 것(해제 검사)의 합과 씬 전환 미니게임에서 나와 돌아올 자리를 복원한 수다. 감시 값만 읽으므로 getter 없이 필드를 올린다.
        PROPERTY( NoSave, ReadOnly, Watch = "Minigame.LeakCount", Tooltip = "Bindings left behind by deactivated minigame scopes in this game instance (leak check; 0 when clean)" )
        uint32 _leakCount{ 0 };
        PROPERTY( NoSave, ReadOnly, Watch = "Minigame.RestoreCount", Tooltip = "Times the scene captured before a scene-switch minigame was restored on leaving" )
        uint32 _restoreCount{ 0 };
    };
} // namespace sw
