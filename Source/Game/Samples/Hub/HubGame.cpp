/**
 * @file HubGame.cpp
 * @brief 허브 게임(마을 · 미니게임 · 온라인 흐름)의 게임 인스턴스입니다.
 *
 * @details 측정용 벤치 하네스(`Client/Dev/StressTestScene`)는 `-gv_stressTestMeshes=N` 이 주어졌을 때만 깨운다.
 *          벤치 · 렌더 확장 시연 · UI 시연은 그리는 개발 장치라 클라이언트 전용 · 개발 전용 소스(`Client/Dev/`)다 — 게임은 그 부분을 `IGameClientSubsystem` 로만 들고,
 *          전용 서버와 배포 구성은 그 소스를 짓지 않아(공장이 없다) 첫 씬을 연다.
 *          장르 키트 시연(`KitDemo/`)은 씬 하나씩이고 미니게임(`hub.minigames.xml`, `MinigameSubsystem`)으로 들어간다 — 키트가 범위에 걸 것(액션 룸의 몬스터 정의)은
 *          미니게임이 게임 기능으로 켜고 끈다(`SW_GAME_FEATURE`, 들어갈 때 걸고 나올 때 거둔다).
 *          도시 건설 미니게임(`FrontierTown/` — 키트 둘의 디렉터를 한 씬에 섞는다)의 도시 쪽은 키트, RTS 쪽(일꾼 · 순찰)은 이 게임의 디렉터다.
 *          나일 도시 미니게임(`NileCity/`)의 디렉터는 도시 건설 키트 디렉터 바탕에 자기 땅 · 자동 계획 · 나일 달력 · 금고를 더한 파생이다.
 *          RTS 매치 미니게임(`StarSkirmish/`)의 디렉터는 RTS 키트의 1 대 1 디렉터에 락스텝 키트를 섞은 파생이다(키트끼리는 서로 모른다).
 *          액션 어드벤처 미니게임(`Velmora/` — 지역을 걷는 키트와 룸 전투 키트를 한 씬에 섞는다)도 지역 전투만 이 게임의 디렉터다.
 *          초원 마을 미니게임(`MeadowVillage/`)은 하우징 · 생물 · 농장 키트를 한 씬에 섞는다 — 집 자동 짓기 디렉터와 한 프로세스 재생(`MeadowNetSimulationGame`)이 이 게임의 몫이다.
 *          마을(`maps/hub`)은 팩의 시작 맵이다. 전용 서버가 띄우면 허브 서버(`Hub/`: 계정마다 진행을 저장하는 공유 월드, NetMMO 복제)가 서고, 클라이언트는
 *          `net.ticketconnect <로그인 주소> <계정> <비밀번호> <서버 이름> <게임 주소>` 로 붙는다(`py -3 -m Scripts login-connect-session mmo`). 지역 효과 시연 · 마을의 이펙트 · 세트(`*.abilities.xml`)와 기본 어빌리티 클래스는 gamesettings `gameFeatures` 의
 *          게임 기능(`HubAbilitiesGameFeature.cpp`)이 게임 범위에 건다.
 *          사격장 미니게임(`Shooter3D/`)의 무기는 게임 기능 `Shooter3D` 가 건다. 온라인(`Online/HubOnlineFlow` — 로그인 · 우편 · 상점 · 매치 세션 · 순위표)은 이 게임이 멤버로 들고
 *          게임 범위에 건다 — 매치형 미니게임(사격장 온라인 매치)의 매칭 창구이기도 하다. 연결은 세션(`OnlineSessionSubsystem`)이 맡고 게임이 열기 전에는 혼자 하는 허브다.
 */
#include "pch.h"

#include "Core/Memory/Memory.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Network/Session/NetMessageChannel.h"
#include "Engine/System/Config/GameConfig.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"

#include "Game/Framework/Kits/Feature/Content/ModSupport/ModSession.h"
#include "Game/Framework/Runtime/Base/Flow/IContentConfiguration.h"
#include "Game/Framework/Runtime/Base/Flow/IGame.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/IMinigameMatchmaking.h"
#include "Game/Framework/Runtime/Base/Save/GameStateSnapshot.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameModuleExports.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Instance/GameInstance.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"
#include "Game/Samples/Hub/Network/HubPawnReplicationComponent.h"
#include "Game/Samples/Hub/Network/HubPickupReplication.h"
#include "Game/Samples/Hub/Network/IHubServer.h"
#include "Game/Samples/Hub/Online/HubOnlineFlow.h"
#include "Game/Samples/Hub/Shooter3D/ShooterBodyMovementComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterEnemyComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterNetPawnComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterPlayerComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterWardComponent.h"

namespace sw
{
    /** @brief 허브 게임 인스턴스입니다. 모드 · 온라인 흐름 · 클라이언트 개발 부분을 들고, 허브 · 사격장의 복제 스키마와 상태 컴포넌트를 올립니다. */
    class HubGame : public GameInstance
    {
    public:
        HubGame();
        ~HubGame() override;

    protected:
        bool onPrepareContent( const ContentPreparationKey& token ) override;
        bool onInitialize() override;
        /** @brief 클라이언트 부분(벤치)이 자기 장면을 띄웠으면 첫 씬을 열지 않습니다. */
        void startFirstScene() override;
        void onUpdate( GameSeconds deltaTime ) override;
        /** @brief 허브 복제 객체 상태(`HubNetObjectState`)와 폰 상태 · 모습(`HubPawnState` · `HubPawnPose`), 바닥에 놓인 것(`HubPickupState`), 사격장의 걸음 · 적 · 소유자 상태의 복제 스키마를 종류 번호마다 핸드셰이크에 올린다 — 칸이 다른 빌드는 접속에서 갈린다. */
        [[nodiscard]] bool onRegisterReplicatedTypes( NetMessageChannel& outChannel ) override;
        /** @brief 상태 스냅샷을 만들기 직전에 부릅니다. 벤치는 절차적으로 생성한 오브젝트라서 정리해 스냅샷에 싣지 않습니다. */
        void onBeforeStateSerialize() override;
        /** @brief 상태 복원이 씬을 교체한 뒤에 부릅니다. 벤치는 스냅샷에 없으므로 다시 만듭니다. */
        void onAfterStateDeserialize() override;

    private:
        /**
         * @brief 이 세션의 모드(`-gv_modList`, 시연 모드 `Test/Mods/demo_lantern` · 벨모라 확장 팩 `Test/Mods/velmora_tidecaves`)입니다. 첫 씬을 열기 전에 적용하고 인스턴스와 함께 뗀다(시나리오 체인의 다음 단계에 남지 않는다).
         *        서버 구성에도 있다 — 서버도 같은 모드 구성으로 서야 클라이언트와 구성 해시가 맞는다.
         */
        unique_ptr<ModSession> _mods;
        /** @brief 클라이언트 전용 개발 부분(벤치 · 렌더 확장 시연, `Client/Dev/HubClientSubsystem.cpp`)입니다. 공장이 없는 구성(전용 서버 · 배포)에는 nullptr 이다. */
        unique_ptr<IGameClientSubsystem> _clientSubsystem;
        HubOnlineFlow                    _onlineFlow; ///< 온라인 흐름(게임 범위 서비스 — 매치형 미니게임의 매칭 창구이기도 하다). 연결은 세션(`OnlineSessionSubsystem`)이 맡는다
    };

    HubGame::HubGame()
        : _mods{ nullptr }
        , _clientSubsystem{ nullptr }
        , _onlineFlow{}
    {
        // 키트 시연 디렉터(GameModeComponent 파생 — ActionPlatformerGameModeComponent …)의 판 상태를 세이브 · 핫 리로드에 싣는다. 바탕 형식 하나로 올리면
        // 파생이 모두 실린다(순회는 파생을 포함하고 상태는 가상 serializeState). 올리지 않으면 game.save · game.load 가 판을 조용히 새로 연다(kitdemo_respawn 4).
        getStateSnapshot().registerStatefulComponent<GameModeComponent>();
        // 사격장 적의 규칙 상태다. 적은 감독이 세운 몸이라 감독의 몸 상태(`GameModeComponent`)가 이 코덱 바이트를 싣는다.
        getStateSnapshot().registerStatefulComponent<ShooterEnemyComponent>();
        // 사격장 플레이어의 무기 · 체력 상태다. 시작에서 첫 값을 둔 뒤 이 바이트를 연다.
        getStateSnapshot().registerStatefulComponent<ShooterPlayerComponent>();
        // 병동 무대 규칙(체력 · 단말 · 경직 · 동료 · 수호자 · 문 · 이면 세계)의 상태다. 올리지 않으면 game.load 가 병동 판을 새로 연다.
        getStateSnapshot().registerStatefulComponent<ShooterWardComponent>();
    }

    HubGame::~HubGame() = default;

    bool HubGame::onPrepareContent( const ContentPreparationKey& token )
    {
        // 모드는 시작 때 한 번 고정한다 — 넷 세션을 열기 전(구성 해시가 와이어 버전에 섞인다) · 첫 씬과 그 에셋을 읽기 전이라 덮어쓴 에셋을 쥔 캐시가 없다.
        // 확장 팩의 층을 카탈로그가 읽기 전이기도 하다(카탈로그는 미니게임에 들어갈 때 읽는다). 켠 모드가 없으면 아무것도 하지 않는다. 요청한 모드를 적용하지 못하면 게임을 띄우지 않는다(요청과 다른 구성으로 조용히 돌지 않는다).
        // 키트 명령(mod.status)은 ModSession 으로, 기동 · 세이브는 IContentConfiguration 으로 찾는다.
        _mods = make_unique<ModSession>( game::getSubsystem<AssetManager>() );
        return _mods->applyForGame( token, game::getSubsystem<const GameConfig>()._packRoot.get() ) && getGameScope().registerBorrowed( _mods.get() ) &&
               getGameScope().registerBorrowed<IContentConfiguration>( _mods.get() );
    }

    bool HubGame::onInitialize()
    {
        return registerScopedSubsystem( &_onlineFlow ) && registerScopedSubsystem<IMinigameMatchmaking>( &_onlineFlow ) && registerScopedSubsystem( &_onlineFlow.getFriends() );
    }

    void HubGame::startFirstScene()
    {
        if ( IGameClientSubsystemFactory* const pFactory = game::findSubsystem<IGameClientSubsystemFactory>() )
            _clientSubsystem = pFactory->createClientSubsystem();
        const bool bBenchRunning = _clientSubsystem != nullptr && _clientSubsystem->initialize();

        // 벤치가 아니면 처음 씬을 엽니다(바탕의 기본 — 실행 설정의 시작 씬, GameSettings 의 타이틀 씬, 시작 맵 순).
        // 에디터 밖에서 실행해도 씬이 없는 채로 뜨지 않게 하고, 배포본이 씬 로드 경로(SCN1, 프리팹 경로 해석)를 실제로 실행하는 곳이기도 합니다.
        if ( bBenchRunning == false )
            GameInstance::startFirstScene();
    }

    void HubGame::onUpdate( GameSeconds deltaTime )
    {
        GameInstance::onUpdate( deltaTime );
        // `GT.Game.update.game` 아래를 둘로 가른다 — 허브의 몫은 온라인 흐름과 클라이언트 개발 부분뿐이다.
        {
            SW_PROFILE_SCOPE( "GT.Game.update.game.online" );
            _onlineFlow.update( *this );
        }
        if ( _clientSubsystem != nullptr )
        {
            SW_PROFILE_SCOPE( "GT.Game.update.game.client" );
            _clientSubsystem->update( deltaTime );
        }
    }

    bool HubGame::onRegisterReplicatedTypes( NetMessageChannel& outChannel )
    {
        using Type = HubNetObjectType;
        return outChannel.registerReplicatedType<HubNetObjectState>( HubNetTypes::get<Type::HubAvatar>() ) &&
               outChannel.registerReplicatedType<HubNetObjectState>( HubNetTypes::get<Type::HubCreature>() ) &&
               outChannel.registerReplicatedType<HubNetObjectState>( HubNetTypes::get<Type::HubHerb>() ) &&
               outChannel.registerReplicatedType<HubPawnState>( HubPawnReplicationComponent::kOwnerStateSchemaID ) &&
               outChannel.registerReplicatedType<HubPawnPose>( HubPawnReplicationComponent::kPawnTypeID ) &&
               outChannel.registerReplicatedType<HubPickupState>( HubPickupReplication::kTypeID ) &&
               outChannel.registerReplicatedType<ShooterPawnNetState>( ShooterNetPawnComponent::kPawnTypeID ) &&
               outChannel.registerReplicatedType<ShooterEnemyNetState>( ShooterNetPawnComponent::kEnemyTypeID ) &&
               outChannel.registerReplicatedType<ShooterOwnerNetState>( ShooterNetPawnComponent::kOwnerStateSchemaID );
    }

    void HubGame::onBeforeStateSerialize()
    {
        if ( _clientSubsystem != nullptr )
            _clientSubsystem->onBeforeStateSerialize();
    }

    void HubGame::onAfterStateDeserialize()
    {
        if ( _clientSubsystem != nullptr )
            _clientSubsystem->onAfterStateDeserialize();
    }
} // namespace sw

SW_IMPLEMENT_GAME_MODULE( sw::HubGame );
