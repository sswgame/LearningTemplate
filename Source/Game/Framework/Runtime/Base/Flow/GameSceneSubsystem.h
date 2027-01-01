/**
 * @file GameSceneSubsystem.h
 * @brief 게임 인스턴스의 씬 흐름입니다 — gamesettings 의 씬 칸(첫 씬 · 입구 · 타이틀) 요청, 맡긴 씬 로드의 끝 알림, 로딩 화면 · 페이드 진행, "타이틀로" 명령.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Task/TaskFuture.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"

namespace sw
{
    struct GameSettings;

    class FrameTimeBudget;
    class ILoadingScreen;
    class SaveBlockList;
    class Scene;
    struct SceneHandle;
    class ScreenTransitionSubsystem;
    class Widget;
    enum class SceneLoadType : uint8; // Engine/World/Scene/SceneSubsystem.h

    /**
     * @class GameSceneSubsystem
     * @brief 게임 인스턴스 서브시스템입니다(`GameInstanceSubsystem::findSubsystem<GameSceneSubsystem>()` · 인스턴스의 `getSubsystem<GameSceneSubsystem>()`). 언리얼 `UGameInstance` 의 맵 이동 · 로딩 화면 연결 자리입니다.
     * @details `GameInstance` 가 생성자에서 자기 gamesettings · 화면 전환 · 로딩 화면을 넘겨 만들고, 초기화(`onInitialize` 앞)에서 씬 로드 받아들임 알림을 건다 —
     *          누가 씬 로드를 요청했든(게임 · 시나리오 · 콘솔) 게임 이동이면 로딩 화면을 띄우고, 끝나면 `SceneLoadCompletedEvent` 를 낸다.
     *          프레임마다 인스턴스가 `update` 를 부른다(넷 세션 · 파생 프레임 앞). 게임 스레드에서만 쓴다.
     */
    class SW_GAME_API GameSceneSubsystem final : public GameInstanceSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived(); ///< 키에 싣지 않는다: 씬 흐름은 스냅숏 복원이 다시 세운다
        SW_SUBSYSTEM_NAME( "GameSceneSubsystem", MemoryTag::Game );
        /** @brief 게임 이동(포털 · 미니게임)의 번호입니다 — 플레이어가 고른 이동이 아니다. */
        static constexpr uint32 kGameplayTravel = 0;

        /** @brief 맡긴 씬 로드의 끝을 받는 함수입니다 — 활성이 된 씬, 실패 · 뒤 요청에 밀렸으면 nullptr. */
        using SceneLoadedFunction = Delegate<void( Scene* pScene )>;
        /**
         * @brief 맡긴 씬이 활성이 된 자리에서 부르는 함수입니다 — 문서 내용이 시작하기 앞이라(`SceneSubsystem::onSceneActivated`) 그 내용을 갈아 끼우는 쪽(스냅숏 복원)이 쓴다.
         * @details 끝 알림(`SceneLoadedFunction`)에서 갈아 끼우면 문서 내용이 한 번 시작해 한 프레임 돈 뒤 지워지고 되살린 내용이 또 시작한다. 결과는 맡긴 쪽이 적어 두고 끝 알림에서 알린다.
         *          다 했으면 true 다. 시작한 예산이 닳아 일이 남았으면 false 이고 다음 프레임에 같은 씬으로 다시 불린다.
         */
        using SceneActivatedFunction = Delegate<bool( Scene& scene, const FrameTimeBudget& budget )>;

        /**
         * @brief @p settings 는 게임 인스턴스의 gamesettings 이고 이 서브시스템보다 오래 산다. 화면 전환 · 로딩 화면은 같은 게임 범위의 형제다(먼저 선다). 로딩 화면은 없을 수 있다(전용 서버 — `IGameInstanceClientExtension` 이 없다).
         * @param saveBlockList 게임 인스턴스의 세이브 막기 문(빌림 — 이 범위보다 먼저 서고 늦게 진다). 맡긴 씬 로드마다 막기를 든다.
         */
        GameSceneSubsystem( const GameSettings& settings, ScreenTransitionSubsystem& screenTransition, ILoadingScreen* pLoadingScreen, SaveBlockList& saveBlockList );
        ~GameSceneSubsystem() override;

        GameSceneSubsystem( const GameSceneSubsystem& )            = delete;
        GameSceneSubsystem& operator=( const GameSceneSubsystem& ) = delete;

        /**
         * @brief 다시 선 인스턴스인지(활성 씬이 이미 있다) 정하고, 씬 로드 받아들임 알림(`SceneSubsystem::onSceneLoadRequested`)을 겁니다 — 첫 씬 요청(`onInitialize` 안) 앞이다.
         * @details 언리얼 로딩 화면 모듈이 PreLoadMap 을 구독하는 것과 같다. 씬 매니저가 없는 게임 범위(테스트)에서는 알림을 걸지 않는다.
         */
        SubsystemInitResult initializeSubsystem() override;
        /** @brief 받아들임 알림을 풀고 맡긴 로드를 잊습니다. */
        void shutdownSubsystem() override;
        /** @brief 화면 전환 · 로딩 화면이 먼저 선다(받아들임 알림이 로딩 화면을 띄운다). */
        span<const utf8* const> getSubsystemDependencies() const override;

        /**
         * @brief 한 프레임을 넘깁니다 — 화면 전환(페이드)을 진행하고, 로딩 화면을 갱신하고, 끝난 씬 로드마다 `SceneLoadCompletedEvent` 를 냅니다(요청 순서).
         * @details 맡긴 씬 로드가 남았거나 씬 매니저가 전환 중이면 로딩 중으로 본다. 페이드와 로딩 화면은 실제 시간(`GameTimeScaleSubsystem::getUnscaledDeltaTime`)으로 돈다 —
         *          게임 시간으로 돌리면 정지 메뉴(게임 시간 0)가 뜬 동안 페이드가 반쯤 검은 채로 멈춘다.
         */
        void update();

        /** @brief `-gv_firstScene` 으로 받은 씬입니다. 주지 않았으면 빈 문자열입니다. */
        static string getFirstSceneOverride();
        /** @brief 타이틀 다음에 여는 씬입니다 — 입구 씬 > 시작 맵. */
        const string& getEntranceScene() const;
        /**
         * @brief `getFirstScene()` 의 로드를 요청합니다. 열 씬이 없거나 요청이 실패하면 false 입니다(실패는 알립니다).
         * @details 그 로드가 끝난(활성 씬이 됐거나 실패한) 뒤의 첫 `update` 가 `SceneLoadCompletedEvent` 를 냅니다.
         *          인스턴스가 살아 있는 월드 위에 다시 섰으면(게임 모듈 핫 리로드 · 백엔드 교체 — 초기화 때 이미 활성 씬이 있었다) 요청하지 않고 false 다.
         *          그 씬은 곧 스냅샷으로 되살아나거나 에디터가 연 씬이다. 언리얼의 핫 리로드도 `GameInstance::Init` 을 다시 부르지 않는다.
         */
        [[nodiscard]] bool requestFirstScene();
        /** @brief `getEntranceScene()` 의 로드를 요청합니다. 타이틀 화면이 "시작" 에서 부릅니다. 레벨 이벤트는 `requestFirstScene` 과 같습니다. */
        [[nodiscard]] bool requestEntranceScene();
        /**
         * @brief gamesettings 의 타이틀 씬(`titleScene`) 로드를 요청합니다. 타이틀 씬이 없거나 요청이 실패하면 false 입니다. 레벨 이벤트는 `requestFirstScene` 과 같습니다.
         * @details 타이틀 씬이 있는 게임이면 `registerSessionCommands` 가 UI 전역 명령 `ReturnToTitle` 로 이 함수를 등록해 일시정지 메뉴에 "타이틀로" 가 보인다
         *          (언리얼 Lyra 의 "Quit to Main Menu", 유니티 템플릿의 메뉴 씬 로드). 없는 게임은 등록하지 않아 단추가 접힌 채다.
         */
        [[nodiscard]] bool requestTitleScene();

        /**
         * @brief @p scenePath 의 로드를 게임 이동으로 요청하고, 끝나면 그 로드의 `SceneLoadCompletedEvent` 바로 뒤에 @p onLoaded 를 부릅니다. 요청이 실패하면 false 이고 @p onLoaded 는 불리지 않습니다.
         * @details 세이브 불러오기(찍은 씬으로 옮긴 뒤 적용)와 깨진 복원 뒤 씬 다시 열기가 쓴다. 이벤트 버스가 없는 범위(도구 · 테스트)에서도 끝을 잃지 않게 이벤트 구독이 아니라
         *          그 로드에 묶인 함수로 받는다(유니티 `LoadSceneAsync(...).completed`, 언리얼은 `OpenLevel` 뒤 `PostLoadMapWithWorld` 구독).
         * @param onActivated 묶여 있으면 그 씬이 활성이 된 자리(내용이 시작하기 앞, @p onLoaded 보다 먼저)에서 부른다 — 연 씬에 스냅숏을 되살리는 쪽이 넘긴다(`SceneActivatedFunction`).
         */
        [[nodiscard]] bool requestSceneLoad( const string& scenePath, const SceneLoadedFunction& onLoaded, uint32 sessionTravel, const SceneActivatedFunction& onActivated = {} );

        /**
         * @brief 플레이어가 고른 이동(타이틀로 · 시작 · 세이브 불러오기)을 하나 시작하고 그 번호를 돌려줍니다 — 앞의 것은 물립니다(마지막에 고른 것이 이긴다).
         * @details 어느 이동이 이기는지는 여기 한 곳이 정한다. 열려 있는 동안 게임 이동(포털 · 미니게임 — 번호 0)은 받지 않는다: 하던 게임이 곧 끝나는데 씬만 먼저 바뀌지 않게.
         *          맡은 쪽은 걸음마다 `isSessionTravelCurrent` 로 아직 제 차례인지 보고(물렸으면 실패로 끝낸다), 끝나면 `endSessionTravel` 을 부른다. 씬을 맡긴 이동은 그 로드의 끝이 닫는다.
         *          언리얼 `UEngine::SetClientTravel` 이 나중 이동으로 앞 이동을 덮고, Lyra 가 메뉴로 나가는 동안 매치 이동을 받지 않는 자리다.
         */
        [[nodiscard]] uint32 beginSessionTravel();
        /** @brief 이동 @p serial 이 아직 열려 있으면 true 입니다(뒤의 것에 물리거나 끝났으면 false). */
        bool isSessionTravelCurrent( uint32 serial ) const { return serial != kGameplayTravel && serial == _openSessionTravel; }
        /** @brief 이동 @p serial 을 닫습니다. 이미 물렸으면 아무것도 하지 않습니다. */
        void endSessionTravel( uint32 serial );
        /** @brief 타이틀 씬이 활성이면 true 입니다 — 게임 진행이 아니다(세이브 막기 · 플레이 시간). */
        bool isOnTitleScene() const { return _titleSaveBlock.isActive(); }

        /** @brief 맡긴 게임 이동이 아직 끝나지 않았으면 true 입니다 — 활성 씬은 곧 내려간다. */
        bool hasPendingSceneLoad() const { return _listPendingSceneLoad.empty() == false; }
        /** @brief 게임 이동이나 플레이어가 고른 이동(세이브 적용 포함)이 끝나지 않았으면 true 입니다 — 활성 씬에 새 일(다른 이동 · 넷 세션)을 걸지 않는다. */
        bool isTraveling() const { return hasPendingSceneLoad() || hasSessionTravel(); }
        /** @brief 로딩 화면이 떠 있으면 true 입니다(전용 서버는 늘 false). */
        bool isShowingLoadingScreen() const;
        /** @brief 이 씬 흐름이 진행하는 화면 전환입니다 — 월드 전환(`WorldSubsystem::requestTransition`)이 화면을 덮고 드러낸다. */
        ScreenTransitionSubsystem& getScreenTransition() { return _screenTransition; }
        /** @brief 타이틀 씬이 있는 게임이면 true 입니다 — 세션 명령(타이틀로)을 걸지 정한다. */
        bool hasTitleScene() const;
        /** @brief @p scenePath 가 타이틀 씬이면 true 입니다. 에셋 id 로 견준다(`PathUtil::isSameAssetID`). */
        bool isTitleScene( const string& scenePath ) const;
        /**
         * @brief 세션 명령(UI 전역 명령 `StartGame` · `ReturnToTitle`)의 등록 구독 하나를 맡깁니다. 여러 번 맡길 수 있고 `unregisterSessionCommands` 가 모두 거둡니다.
         * @details 거는 일은 클라이언트 전용 부분(`IGameInstanceClientExtension::registerSessionCommands`)이 한다 — 씬 흐름은 UI 를 모른다. 게임 인스턴스가 종료의 맨 앞에서 거둔다.
         */
        void holdSessionCommand( Subscription registration );
        void unregisterSessionCommands();
        /** @brief UI 전역 명령 `ReturnToTitle` 의 처리 함수입니다(일시정지 메뉴의 "타이틀로"). 클라이언트 전용 부분이 이 함수를 명령에 건다. */
        void onReturnToTitleCommand( const hashed_string& command, Widget& source );
        /** @brief UI 전역 명령 `StartGame` 의 처리 함수입니다(메인 메뉴의 "시작" — 타이틀 다음 씬 `getEntranceScene`). 클라이언트 전용 부분이 이 함수를 명령에 건다. */
        void onStartGameCommand( const hashed_string& command, Widget& source );

    private:
        /** @brief 맡긴 씬 로드 하나입니다. 끝나면 `update` 가 `SceneLoadCompletedEvent` 를 내고 목록에서 뺍니다. */
        struct PendingSceneLoad
        {
            string                  _scenePath;
            TaskFuture<SceneHandle> _future;
            Subscription            _saveBlock;       ///< 로드가 끝날 때까지 세이브를 막는다 — 반쯤 선 씬 · 옛 씬을 새 씬 이름으로 쓰지 않게 한다(목록에서 빠지면 풀린다)
            uint32                  _sessionTravel{}; ///< 이 로드가 닫을 플레이어의 이동(`kGameplayTravel` 이면 없음)
            SceneLoadedFunction     _onLoaded;        ///< 끝을 받을 함수(`requestSceneLoad`) — 묶이지 않았으면 이벤트만 낸다
            SceneActivatedFunction  _onActivated;     ///< 활성이 된 자리에서 내용을 갈아 끼울 함수(`requestSceneLoad`) — 묶이지 않았거나 다 갈아 끼웠으면 비었다
            uint64                  _lastSceneSerial; ///< 맡길 때 이미 올라 있던 마지막 씬의 핸들 번호다. 활성화가 여러 프레임에 걸치므로, 그 도중에 맡긴 같은 경로의 요청을 앞 씬에 부르지 않게 견준다
        };

        /**
         * @brief @p scenePath 의 로드를 `SceneSubsystem` 에 게임 이동으로 맡깁니다. 로딩 화면은 `onSceneLoadRequested` 가 붙인다.
         * @return 경로가 비었으면 조용히 false, 맡기지 못했으면 알리고 false 입니다(그때는 이벤트도 없습니다).
         */
        [[nodiscard]] bool requestLoadScene( const string& scenePath, const utf8* pWhich, uint32 sessionTravel );
        /** @brief 씬 로드 받아들임 알림입니다. 게임 이동(`SceneLoadType::Travel`)이면 대기 목록에 넣고 로딩 화면을 띄웁니다. */
        void onSceneLoadRequested( const string& scenePath, SceneLoadType type, const TaskFuture<SceneHandle>& future );
        /** @brief 씬이 활성이 됐다는 알림입니다 — 이 활성화가 답인 맡긴 로드(같은 경로 · 이 씬보다 먼저 맡겼다 · 아직 답이 없다)의 내용 갈아 끼우기를 맡긴 순서로 부릅니다. 남았으면 @p outPending 을 켭니다. */
        void onSceneActivated( Scene& scene, const FrameTimeBudget& budget, bool& outPending );
        /** @brief 활성 씬 @p scenePath 가 타이틀 씬이면 세이브를 막고, 아니면 풉니다 — 타이틀은 게임 진행이 아니라 저장하면 이어 하기가 타이틀을 연다. */
        void updateTitleSaveBlock( const string& scenePath );
        /** @brief 하던 진행을 잊게 합니다 — 타이틀로 · 시작이 부른다(`AutosaveController::beginNewGame` · `WorldSubsystem::clear`). */
        static void resetRunningProgress();
        /** @brief 끝난 씬 로드마다 `SceneLoadCompletedEvent` 를 내고 묶인 함수를 부릅니다(요청 순서). 받는 쪽이 새 로드를 요청해도 된다 — 끝난 것을 먼저 목록에서 뺀 뒤 알린다. */
        void publishFinishedSceneLoads();
        /** @brief 게임이 처음 여는 씬입니다 — `-gv_firstScene` > 타이틀 씬 > 시작 맵(gamesettings). 모두 비었으면 빈 문자열입니다. */
        string getFirstScene() const;
        /** @brief 플레이어가 고른 이동이 하나라도 열려 있으면 true 입니다. */
        bool hasSessionTravel() const { return _openSessionTravel != kGameplayTravel; }

    private:
        const GameSettings&        _settings;                       ///< 게임 인스턴스의 gamesettings(빌림 — 인스턴스가 이 범위보다 오래 든다)
        ScreenTransitionSubsystem& _screenTransition;               ///< 같은 게임 범위의 화면 전환(빌림)
        ILoadingScreen*            _pLoadingScreen;                 ///< 같은 게임 범위의 로딩 화면(빌림, 없으면 nullptr — 전용 서버)
        SaveBlockList&             _saveBlockList;                  ///< 게임 인스턴스의 세이브 막기 문(빌림)
        vector<PendingSceneLoad>   _listPendingSceneLoad;           ///< 맡겼지만 아직 끝을 알리지 않은 씬 로드
        Subscription               _titleSaveBlock;                 ///< 활성 씬이 타이틀인 동안 세이브를 막는다(`updateTitleSaveBlock`)
        Subscription               _sceneLoadRequestedSubscription; ///< 씬 로드 받아들임 알림의 구독(초기화가 걸고 종료가 푼다)
        Subscription               _sceneActivatedSubscription;     ///< 씬 활성화 알림의 구독(초기화가 걸고 종료가 푼다)
        vector<Subscription>       _listSessionCommandRegistration; ///< UI 전역 명령(StartGame · ReturnToTitle)의 등록 구독(`holdSessionCommand` 가 받는다)
        uint32                     _openSessionTravel;              ///< 열려 있는 플레이어의 이동(`kGameplayTravel` 이면 없음)
        uint32                     _lastSessionTravel;              ///< 마지막으로 매긴 번호
        uint8                      _bResumingWorld;                 ///< 초기화 때 이미 활성 씬이 있었다(다시 선 인스턴스) — 첫 씬을 요청하지 않는다
    };
} // namespace sw
