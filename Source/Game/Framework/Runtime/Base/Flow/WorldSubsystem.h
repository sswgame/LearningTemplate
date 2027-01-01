/**
 * @file WorldSubsystem.h
 * @brief 갈 수 있는 곳(`WorldDef`, `*.worlds.xml`) 사이의 이동입니다 — 떠나는 곳의 상태를 수명대로 떠 두거나 버리고, 데려갈 것을 옮기고, 도착해 입구에 세웁니다.
 * @details 씬 하나를 덮고 돌아오는 `MinigameSubsystem`(스택)과 달리 오가는 곳이 대등하다 — 떠난 곳마다 기록 하나(`WorldRecord`)가 남고, 다시 가면 그 상태로 선다.
 *          언리얼은 여행 URL 과 레벨 스트리밍에, 유니티는 `SceneManager` 호출에 이 결정을 흩어 두고 떠난 곳의 상태는 게임이 손으로 저장한다.
 *          상태는 새로 뜨지 않고 있는 것을 쓴다: 씬은 `SuspendedScene`(미니게임이 덮은 씬과 같은 형식), 하위 레벨은 `SceneSubLevelSubsystem::stashSubLevel`, 데이터 레이어는 바탕 씬.
 *          이동은 어디서 끝나든(도착 · 실패 · 다른 이동에 밀림) 자리 하나(`completeTravel`)에서 맺는다 — 씬이 바뀌었으면 데려온 진행을 얹은 뒤에야 저장을 풀고 알린다.
 *          찍기 · 도착은 모두 `update`(틱 밖)에서 한다 — 되살린 씬은 활성이 된 프레임에 아직 시작하지 않았고, 플레이어 조종자는 그 첫 틱이 세운다.
 *          shortcut: 되살린 씬의 첫 틱은 데려온 진행을 얹기 앞이라 떠날 때의 플래그로 돈다. 그 한 틱에 플래그로 갈리는 규칙이 생기면 씬이 시작하기 앞에 얹을 자리를 판 상태에 낸다.
 *          shortcut: 떠난 씬을 되살리면 파생 인스턴스 상태(`GameInstance::getStateInstance`)도 떠날 때로 돌아간다. 지금은 그 상태를 든 게임이 없다 — 생기면 데려가는 것(`CarriedState`)에 더한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Runtime/Base/Flow/WorldDef.h"
#include "Game/Framework/Runtime/Base/Save/SuspendedScene.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FrameTimeBudget;
    class GameObject;
    class IGameStateHost;
    class Scene;
    class SubsystemCollection;
    class WorldCatalog;
    struct GamePack;

    /**
     * @class WorldSubsystem
     * @brief 게임 인스턴스 서브시스템입니다(`GameInstanceSubsystem::findSubsystem<WorldSubsystem>()`). 게임 스레드에서만 부릅니다. 월드 파일이 없는 게임에서는 아무 일도 안 합니다.
     */
    class SW_GAME_API WorldSubsystem final : public GameInstanceSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived(); ///< 키에 싣지 않는다: 키를 찍은 판 안에서 씬이 바뀌지 않는다
        SW_SUBSYSTEM_NAME( "WorldSubsystem", MemoryTag::Game );

        /** @brief 이동의 끝을 받는 함수입니다 — 도착한 활성 씬, 이동이 졌거나 다른 이동에 밀렸으면 nullptr. */
        using ArrivedFunction = Delegate<void( Scene* pScene )>;

        /** @brief 떠난 곳 하나의 기록입니다. 하위 레벨은 바탕 씬이 상태를 들므로 봉투 없이 언제 떠났는지만 적는다. */
        struct SW_GAME_API WorldRecord
        {
            hashed_string   _world;    ///< 월드 id
            optional<int32> _leftDay;  ///< 떠난 게임 날짜(시계가 없는 씬이면 없음)
            uint32          _run{ 0 }; ///< 떠날 때의 판 번호 — 그 판이 끝났으면 `Run` 월드는 되살리지 않고, 다른 월드는 되살린 뒤 그 판의 플래그를 지운다
            SuspendedScene  _scene;    ///< 떠난 씬. 하위 레벨이면 바탕 씬의 경로만 있다
            uint8           _bSubLevel{ SW_FALSE };

            SW_DECLARE_STATE_IO();
        };
        /** @brief 바탕 씬에 더해 연 월드(하위 레벨 · 데이터 레이어)입니다. 한 번에 하나다. */
        struct AddedWorld
        {
            hashed_string _world;     ///< 비면 없음
            string        _scenePath; ///< 바탕 씬
            uint32        _run{ 0 };  ///< 들어갈 때의 판 번호
        };
        /** @brief 세이브에 싣는 상태입니다(`writeSaveState`). 바이트 하나를 다 차지한다. */
        struct SW_GAME_API SavedState
        {
            uint32              _runSerial{ 0 }; ///< 지금 판의 번호(`endRun` 마다 오른다)
            uint32              _sceneRun{ 0 };  ///< 활성 씬에 들어왔을 때의 판 번호
            AddedWorld          _added;
            vector<WorldRecord> _listRecord;

            SW_DECLARE_STATE_IO();
        };

        /** @brief @p gameScope 는 형제 서비스(씬 흐름 · 미니게임 · 세이브)가 있는 게임 범위, @p gamePack 은 월드 파일의 팩, @p owner 는 씬을 찍고 되살리는 인스턴스입니다. 셋 다 이 서브시스템보다 오래 산다. */
        WorldSubsystem( SubsystemCollection& gameScope, const GamePack& gamePack, IGameStateHost& owner );
        ~WorldSubsystem() override;

        WorldSubsystem( const WorldSubsystem& )            = delete;
        WorldSubsystem& operator=( const WorldSubsystem& ) = delete;

        SubsystemInitResult initializeSubsystem() override;
        /** @brief 하던 이동을 알리지 않고 버립니다 — 알림을 받을 씬이 함께 내려간다. */
        void                    shutdownSubsystem() override;
        span<const utf8* const> getSubsystemDependencies() const override;

        /**
         * @brief 월드 @p worldID 의 입구 @p entrance 로 이동을 겁니다. 틱 도중에 불러도 됩니다 — 다음 `update` 부터 옮긴다.
         * @param entrance 비면 그 씬의 플레이어 자리(전에 떠난 곳이면 떠날 때 자리)에 선다. 같은 씬에 있으면 그 자리 그대로다.
         * @param pTraveler 이동하는 플레이어의 폰이나 조종자 오브젝트입니다 — 씬이 바뀌지 않으면 그 사람만 입구에 선다. nullptr 이면 모두다. 씬을 바꾸는 이동은 늘 모두 간다.
         * @return 없는 월드 · 입구거나, 들어갈 조건이 거짓이거나, 이미 이동 중이거나, 미니게임 안이거나, 넷 세션이 열렸는데 씬 내용이 바뀌거나 누가 가는지 모르는 이동이면 까닭을 알리고 false 입니다(@p onArrived 는 불리지 않는다).
         */
        [[nodiscard]] bool requestTravel( const hashed_string& worldID, const hashed_string& entrance, const GameObject* pTraveler, const ArrivedFunction& onArrived = {} );
        /** @brief 씬 @p scenePath 를 여는 월드로 이동을 겁니다(자리는 @p onArrived 가 정한다 — 타일 맵의 워프). 그 씬을 여는 월드 줄이 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool requestTravelToMap( string_view scenePath, const ArrivedFunction& onArrived );
        /** @brief 건 이동이 아직 끝나지 않았으면 true 입니다 — 도착한 씬이 이미 도는 첫 프레임도 든다. 그동안 미니게임은 들어가지 않는다(`MinigameSubsystem::enter`). */
        [[nodiscard]] bool isTraveling() const { return _travel.has_value(); }
        /** @brief 지금 있는 월드의 id 입니다(더해 연 월드가 먼저다). 월드 줄이 없는 씬이면 빈 이름입니다. */
        [[nodiscard]] hashed_string findCurrentWorldID() const;
        /**
         * @brief 게임의 판을 끝냅니다 — 활성 씬의 판 · 파티 · 플레이어 표에서 수명이 `Run` 인 플래그를 지우고, `Run` 월드의 상태를 이 뒤로 되살리지 않습니다. 판을 끝내는 자리는 이것 하나다(행동 `run.end`).
         * @details 미니게임의 한 판은 게임의 판이 아니다 — 미니게임은 제가 켠 플래그만 지운다.
         * @return 미니게임 안이거나, 데려가는 진행이 아직 도착하지 않았거나, 서버의 월드면 까닭을 알리고 false 이며 아무것도 바꾸지 않습니다.
         */
        [[nodiscard]] bool endRun();
        /** @brief 이동을 진행하고, 지금 월드의 이웃을 미리 읽습니다 — `GameInstance::update`(틱 밖)가 미니게임 뒤 · 씬 흐름 앞에 부른다. */
        void update();

        /** @brief 세이브 봉투의 머리에 실을 상태를 씁니다. 실을 것이 없으면 빈 바이트입니다. 쓰지 못하면 알리고 false 입니다. */
        [[nodiscard]] bool writeSaveState( vector<uint8>& outBytes ) const;
        /** @brief `writeSaveState` 의 짝입니다. 빈 바이트면 빈 상태입니다. 깨졌으면 오류를 남기고 false 이고, 읽지 못한 기록 하나(지운 씬)는 경고하고 그것만 뺍니다. */
        [[nodiscard]] static bool readSaveState( const vector<uint8>& bytes, SavedState& outState );
        /** @brief 되살린 세이브의 상태로 바꿉니다. 하던 이동은 졌다고 알리고 버립니다. */
        void applySavedState( SavedState state );
        /** @brief 떠난 곳의 상태와 하던 이동을 모두 버립니다 — 새 게임 · 타이틀로. */
        void clear() { applySavedState( SavedState{} ); }

    private:
        using CatalogList = vector<SharedAssetRef<WorldCatalog>>;

        /** @brief 이동의 단계입니다. 한 `update` 에 여러 단계를 지날 수 있다. */
        ENUM()
        enum class TravelStep : uint8
        {
            Requested,    ///< 더해 연 월드를 닫는다. 떠나는 씬을 세이브에 실어야 하는데 저장이 막혔으면 풀리기를 기다린다
            Closing,      ///< 닫힌 뒤 씬을 바꾸거나 월드를 더한다
            LoadingScene, ///< 씬 흐름이 끝을 알리기를 기다린다(`onSceneLoaded`)
            Opening,      ///< 연 것이 다 서면 도착이다
            Ending,       ///< 끝이 정해졌다(`endTravel`) — 지금 씬이 시작했으면 맺는다(`completeTravel`)
        };
        /** @brief 하는 이동 하나입니다. */
        struct Travel
        {
            WorldDef              _target;
            hashed_string         _entrance;
            ArrivedFunction       _onArrived;
            optional<WorldDef>    _closed;           ///< 떠나며 닫은 더해 연 월드 — 이동이 지면 다시 연다
            optional<WorldRecord> _left;             ///< 찍어 둔 떠난 씬. 새 씬이 서면 기록이 된다
            hashed_string         _destination;      ///< 도착할 씬을 바꿔 여는 월드(데이터 레이어 월드면 바탕 씬의 것). 없으면 빈 이름
            Subscription          _saveBlock;        ///< 옮기는 동안 저장을 막는다
            GameObjectHandle      _traveler;         ///< 이동하는 사람. 무효면 모두
            uint64                _sceneSerial{ 0 }; ///< 이동이 서 있는 활성 씬(`Scene::getHandleSerial`) — 달라졌으면 다른 이동에 밀렸다
            uint32                _serial{ 0 };      ///< 늦게 온 씬 로드의 끝을 가른다
            TravelStep            _step{ TravelStep::Requested };
            bool                  _bWaitLogged{ false };
            bool                  _bNewScene{ false };      ///< 씬이 바뀌었다 — 끝이 어떻든 데려온 상태를 얹는다
            bool                  _bRunEnded{ false };      ///< 되살린 씬을 떠난 뒤에 판이 끝났다 — 그 씬에 남은 옛 판의 플래그를 지운다
            bool                  _bRestoreFailed{ false }; ///< 도착할 씬의 떠 둔 상태를 되살리지 못했다
            bool                  _bArrived{ false };       ///< `Ending` 의 끝이 도착이다
        };

        /** @brief 이동할 월드를 찾고 지금 갈 수 있는지 봅니다. 못 가면 그 까닭입니다. */
        [[nodiscard]] expected<WorldDef> findTravelTarget( const hashed_string& worldID, const hashed_string& entrance, const GameObject* pTraveler ) const;
        void                             beginTravel( WorldDef target, const hashed_string& entrance, const GameObject* pTraveler, const ArrivedFunction& onArrived );
        /** @brief 단계를 하나 넘깁니다(아래 다섯도 같다). 다음 단계를 이 프레임에 이어 해도 되면 true 입니다. 이동을 맺었으면 `_travel` 이 비고 false 입니다. */
        bool advanceTravel();
        bool closeAddedWorld( const CatalogList& listCatalog, Scene& scene );
        bool leaveScene( const CatalogList& listCatalog, Scene& scene );
        bool openInScene( const CatalogList& listCatalog, Scene& scene );
        bool finishOpening( Scene& scene );
        /** @brief 도착할 씬이 활성이 됐습니다(내용이 시작하기 앞) — 떠 둔 상태가 있으면 되살립니다(`GameSceneSubsystem::SceneActivatedFunction`). */
        bool restoreScene( uint32 serial, const FrameTimeBudget& budget );
        void onSceneLoaded( Scene* pScene, uint32 serial );
        /** @brief 이동의 끝을 정합니다 — 진 까닭은 부른 쪽이 남겼다. 맺기(얹기 · 입구 · 알림)는 다음 `advanceTravel` 의 `completeTravel` 하나가 하므로 끝내는 쪽이 빠뜨릴 것이 없다. */
        void endTravel( bool bArrived );
        /** @brief 정해진 끝을 맺습니다 — 씬이 바뀌었으면 데려온 상태를 얹고, 도착이면 입구에 세우고, 떠나려던 씬에서 졌으면 닫은 월드를 다시 엽니다. 지금 씬이 시작하기 앞이면 기다립니다. */
        bool completeTravel( Scene* pScene );
        /** @brief 이동한 사람을 입구에 세웁니다. 입구 없는 이동이면 할 일이 없다. */
        void placeAtEntrance( const Scene& scene );
        /** @brief 이동을 비우고 @p pArrived 로 알립니다. @p bReopen 이면 닫은 월드를 다시 여는 이동을 겁니다. `completeTravel` 과 상태를 통째로 바꾸는 `applySavedState` 만 부른다. */
        void closeTravel( Scene* pArrived, bool bReopen );
        /** @brief 저장이 풀리기를 기다린다고 이동마다 한 번 남깁니다. */
        void logSaveWait();

        /** @brief 미니게임에 들어 있거나 드나드는 중이면 true 입니다 — 활성 씬이 이 흐름의 것이 아니다. */
        [[nodiscard]] bool isInMinigame() const;
        /** @brief 씬 @p scene 의 표마다 수명이 `Run` 인 플래그를 지웁니다. */
        static void endRunFlags( const Scene& scene );

        /** @brief 게임이 싣는 월드 목록입니다. 팩 없이 선 인스턴스(도구 · 테스트)는 월드가 없다. */
        [[nodiscard]] expected<CatalogList> loadCatalogs() const;
        /** @brief 활성 씬 @p scene 에 더해 연 월드입니다. 열려 있지 않으면 nullptr 입니다(기록만 남고 씬이 다시 열린 경우 포함). */
        const WorldDef* findAddedWorld( const CatalogList& listCatalog, const Scene& scene ) const;
        /** @brief 활성 씬 @p scene 에서 지금 있는 월드입니다(더해 연 월드가 먼저다). 없으면 nullptr 입니다. */
        const WorldDef* findCurrentWorld( const CatalogList& listCatalog, const Scene& scene ) const;
        /** @brief 씬 @p scene 을 떠날 때 떠 둘 월드입니다. 월드 줄이 없거나 버릴 상태면 nullptr 입니다. */
        const WorldDef* findKeptWorld( const CatalogList& listCatalog, const Scene& scene ) const;
        /** @brief 떠나는 씬을 세이브에 실어야 하는데 지금 저장이 막혔으면 true 입니다. */
        bool isWaitingForSave( const CatalogList& listCatalog, const Scene& scene ) const;
        /** @brief 이동의 월드가 활성 씬 @p scene 이 아닌 씬에 있으면 true 입니다. */
        bool needsSceneLoad( const Scene& scene ) const;

        WorldRecord* findRecord( const hashed_string& worldID, string_view scenePath );
        void         removeRecord( const hashed_string& worldID, string_view scenePath );
        /** @brief 기록을 넣습니다 — 같은 월드 · 씬의 것을 바꾼다. */
        void setRecord( WorldRecord record );
        /** @brief 월드 @p world 의 기록 @p record 를 되살리지 않아야 하면 true 입니다(날짜가 바뀌었다 · 그 판이 끝났다). */
        bool isExpired( const WorldDef& world, const WorldRecord& record ) const;
        bool isRunEnded( const WorldDef& world, uint32 run ) const { return world._lifetime == WorldLifetime::Run && run != _state._runSerial; }
        /** @brief 이웃의 씬을 미리 읽습니다. 미리 읽기는 원하는 동안 프레임마다 다시 청해야 붙든다(`SceneSubsystem::preloadScene`). */
        void preloadNeighbors( const Scene& scene );

    private:
        SubsystemCollection& _gameScope;
        const GamePack&      _gamePack;
        IGameStateHost&      _owner;
        SavedState           _state; ///< shortcut: 떠난 씬마다 봉투를 메모리와 세이브에 통째로 든다. 들를 곳이 많아 세이브 크기가 문제되면 처음 상태와의 차이만 싣는다
        optional<Travel>     _travel;
        vector<string>       _listNeighborScene;   ///< 지금 월드의 이웃이 여는 씬
        hashed_string        _neighborAdded;       ///< `_listNeighborScene` 을 모은 때 더해 연 월드
        uint64               _neighborSceneSerial; ///< `_listNeighborScene` 을 모은 씬
        uint64               _sceneSerial;         ///< 마지막으로 본 활성 씬
        uint32               _lastTravelSerial;
    };
} // namespace sw
