#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetSequence/Editor/Sample/SequenceNetSimulationGame.h"

#include "Core/Base/StdHeaders.h"
#include "Core/Container/vector.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchValue.h"
#include "Dev/Game/Network/NetSimulation/NetSimulationGameRegistry.h"

#include "Engine/Gameplay/Behavior/FlagRegistry.h"
#include "Engine/Gameplay/Sequencer/SequenceAsset.h"
#include "Engine/Gameplay/Sequencer/SequencePlayerComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Feature/Network/NetSequence/SequenceNetSessionComponent.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerStateComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/RemoteControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/SequenceTriggerComponent.h"

namespace sw
{
    namespace
    {
        constexpr const utf8* kSessionName    = "SessionState";
        constexpr const utf8* kNetSessionName = "NetSession";
        constexpr const utf8* kLocalName      = "LocalController";

        /** @brief 폰 오브젝트 이름(`Pawn<n>`)입니다. */
        hashed_string makePawnName( int32 playerNumber )
        {
            fixed_string<constant::buffer::kMax32> name;
            formatstring( name, "Pawn%#", playerNumber );
            return hashed_string( name.view() );
        }

        /** @brief 원격 조종자 오브젝트 이름(`Controller<n>`)입니다. */
        hashed_string makeControllerName( int32 playerNumber )
        {
            fixed_string<constant::buffer::kMax32> name;
            formatstring( name, "Controller%#", playerNumber );
            return hashed_string( name.view() );
        }

        void addDirector( GameObjectManager& manager, const utf8* pName, int32 frameCount )
        {
            GameObject*              pDirector = manager.createGameObject( hashed_string( pName ) );
            SequencePlayerComponent* pPlayer   = pDirector != nullptr ? pDirector->addComponent<SequencePlayerComponent>() : nullptr;
            if ( pPlayer == nullptr )
                return;
            SequenceAsset asset;
            asset._frameMin = 0;
            asset._frameMax = frameCount;
            pPlayer->setSequence( asset );
            pPlayer->setAutoPlay( false ); // 트리거가 튼다 — 켜 두면 모든 월드가 시작 때 스스로 틀어 서버 판정 · 대상이 의미를 잃는다
        }

        void addTrigger( GameObjectManager& manager, const utf8* pName, const utf8* pDirectorName, const utf8* pFlag, SequenceTriggerAudience audience )
        {
            GameObject*               pTriggerObject = manager.createGameObject( hashed_string( pName ) );
            SequenceTriggerComponent* pTrigger       = pTriggerObject != nullptr ? pTriggerObject->addComponent<SequenceTriggerComponent>() : nullptr;
            const GameObject*         pDirector      = manager.findGameObjectByName( hashed_string( pDirectorName ) );
            const expected<FlagName>  progressFlag   = FlagRegistry::resolve( pFlag, pName ); // 선언은 common 팩 표(*.flags.xml)
            const bool                bObjectsFound  = pTrigger != nullptr && pDirector != nullptr;
            if ( bObjectsFound == false || progressFlag.has_value() == false )
                return;
            pTrigger->setSequence( pDirector->getHandle() );
            pTrigger->setProgressFlag( *progressFlag );
            pTrigger->setAudience( audience );
        }

        /** @brief 월드 하나의 세션입니다 — 등록한 게임이면 서버가 정해진 차례로 진입을 열고, 감시 값을 냅니다. */
        class SequenceNetSimulationSession final : public INetSimulationSession
        {
        public:
            SequenceNetSimulationSession( NetSimulationWorld& world, SequenceNetSimulationSchedule schedule )
                : _pWorld{ &world }
                , _scheduleTick{ 0 }
                , _schedule{ schedule }
                , _bSecondOpened{ SW_FALSE }
            {
            }

            void onTickEnd( NetSimulationWorld& world, float32 /*deltaTime*/ ) override
            {
                if ( world.isServer() == false || _schedule != SequenceNetSimulationSchedule::Scheduled )
                    return;
                if ( _scheduleTick == 0 )
                {
                    vector<int32> listConnection;
                    world.getPeers().collectConnected( listConnection );
                    if ( listConnection.size() >= 2 )
                        _scheduleTick = world.getLocalTick() + SequenceNetSimulationGame::kScheduleDelay;
                    return;
                }
                if ( world.getLocalTick() == _scheduleTick )
                {
                    (void)SequenceNetSimulationGame::activateTrigger( world, SequenceNetSimulationGame::kEveryoneTrigger, 1 );
                    (void)SequenceNetSimulationGame::activateTrigger( world, SequenceNetSimulationGame::kPlayerTrigger, 1 );
                    return;
                }
                const bool bFirstDone = world.getLocalTick() > _scheduleTick && SequenceNetSimulationGame::isTriggerPlaying( world, SequenceNetSimulationGame::kPlayerTrigger ) == false;
                if ( bFirstDone && _bSecondOpened == SW_FALSE )
                {
                    (void)SequenceNetSimulationGame::activateTrigger( world, SequenceNetSimulationGame::kPlayerTrigger, 2 );
                    _bSecondOpened = SW_TRUE;
                }
            }

            bool readValue( string_view key, AutomationWatchValue& outValue ) const override
            {
                // 키가 가리키는 디렉터만 찾는다(키마다 이름 조회 둘을 하지 않는다)
                if ( key == "EveryonePlaying" || key == "EveryoneFrame" )
                {
                    const SequencePlayerComponent* pEveryone = SequenceNetSimulationGame::findDirector( *_pWorld, SequenceNetSimulationGame::kEveryoneDirector );
                    if ( pEveryone == nullptr )
                        return false;
                    outValue.setNumber( key == "EveryonePlaying" ? pEveryone->isPlaying() : pEveryone->getCurrentFrame() );
                    return true;
                }
                if ( key == "PlayerPlaying" || key == "PlayerStarts" )
                {
                    const SequencePlayerComponent* pPlayer = SequenceNetSimulationGame::findDirector( *_pWorld, SequenceNetSimulationGame::kPlayerDirector );
                    if ( pPlayer == nullptr )
                        return false;
                    outValue.setNumber( key == "PlayerPlaying" ? pPlayer->isPlaying() : pPlayer->getHistory().countOfType( SequenceHistoryType::Started ) );
                    return true;
                }
                return readServerValue( key, outValue );
            }

        private:
            bool readServerValue( string_view key, AutomationWatchValue& outValue ) const
            {
                if ( _pWorld->isServer() == false )
                    return false;
                const SequenceNetSessionComponent* pNet = SequenceNetSimulationGame::findNetSession( *_pWorld );
                if ( key == "SkipRejected" && pNet != nullptr )
                {
                    outValue.setNumber( pNet->getServer().getStats()._skipRejectedCount );
                    return true;
                }
                if ( key == "SkipAccepted" && pNet != nullptr )
                {
                    outValue.setNumber( pNet->getServer().getStats()._skipAcceptedCount );
                    return true;
                }
                if ( key == "EveryoneSeen" )
                {
                    const GameObject*         pSessionObject = _pWorld->getObjectManager().findGameObjectByName( hashed_string( kSessionName ) );
                    const GameStateComponent* pSession       = pSessionObject != nullptr ? pSessionObject->getComponent<GameStateComponent>() : nullptr;
                    if ( pSession == nullptr )
                        return false;
                    const optional<int32> everyoneSeen = pSession->getFlags().findDeclaredFlag( SequenceNetSimulationGame::kEveryoneFlag );
                    if ( everyoneSeen.has_value() == false )
                        return false;
                    outValue.setNumber( *everyoneSeen );
                    return true;
                }
                // "PlayerSeen<번호>" — 번호를 키에서 읽는다(번호마다 키 글을 서식해 견주지 않는다)
                constexpr string_view kSeenPrefix = "PlayerSeen";
                if ( StringUtil::startsWith( key, kSeenPrefix ) == false )
                    return false;
                int32      playerNumber = 0;
                const bool bNumberValid = StringUtil::parseInt( key.substr( kSeenPrefix.size() ), playerNumber ) && 1 <= playerNumber && playerNumber <= SequenceNetSimulationGame::kMaxPlayerCount;
                if ( bNumberValid == false )
                    return false;
                const PlayerStateComponent* pState = SequenceNetSimulationGame::findPlayerState( *_pWorld, playerNumber );
                if ( pState == nullptr )
                    return false;
                const optional<int32> playerSeen = pState->getProgressFlags().findDeclaredFlag( SequenceNetSimulationGame::kPlayerFlag );
                if ( playerSeen.has_value() == false )
                    return false;
                outValue.setNumber( *playerSeen );
                return true;
            }

        private:
            NetSimulationWorld*           _pWorld;       ///< 이 세션을 가진 월드(월드가 세션보다 오래 산다)
            uint32                        _scheduleTick; ///< 첫 진입을 열 서버 틱(0 = 클라이언트 둘을 기다린다)
            SequenceNetSimulationSchedule _schedule;
            uint8                         _bSecondOpened; ///< 둘째 플레이어의 진입을 열었다
        };
    } // namespace

    SequenceNetSimulationGame::SequenceNetSimulationGame( SequenceNetSimulationSchedule schedule )
        : _schedule{ schedule }
    {
    }

    unique_ptr<INetSimulationGame> SequenceNetSimulationGame::create()
    {
        return make_unique<SequenceNetSimulationGame>( SequenceNetSimulationSchedule::Scheduled );
    }

    bool SequenceNetSimulationGame::isTriggerPlaying( NetSimulationWorld& world, const utf8* pTriggerName )
    {
        const GameObjectManager&        manager  = world.getObjectManager();
        const GameObject*               pObject  = manager.findGameObjectByName( hashed_string( pTriggerName ) );
        const SequenceTriggerComponent* pTrigger = pObject != nullptr ? pObject->getComponent<SequenceTriggerComponent>() : nullptr;
        if ( pTrigger == nullptr )
            return false;
        for ( const SequenceTriggerPlay& play : pTrigger->getPlays() )
        {
            const GameObject*              pDirector = manager.resolveGameObject( play._director );
            const SequencePlayerComponent* pPlayer   = pDirector != nullptr ? pDirector->getComponent<SequencePlayerComponent>() : nullptr;
            if ( pPlayer != nullptr && pPlayer->isPlaying() )
                return true;
        }
        return false;
    }

    unique_ptr<INetSimulationSession> SequenceNetSimulationGame::createSession( NetSimulationWorld& world )
    {
        GameObjectManager& manager        = world.getObjectManager();
        GameObject*        pSessionObject = manager.createGameObject( hashed_string( kSessionName ) );
        if ( pSessionObject != nullptr )
        {
            GameStateComponent* pSession = pSessionObject->addComponent<GameStateComponent>();
            if ( pSession != nullptr )
                (void)pSession->initialize( GameStateDesc{} );
        }
        addDirector( manager, kEveryoneDirector, kEveryoneFrames );
        addDirector( manager, kPlayerDirector, kPlayerFrames );
        addTrigger( manager, kEveryoneTrigger, kEveryoneDirector, kEveryoneFlag, SequenceTriggerAudience::Everyone );
        addTrigger( manager, kPlayerTrigger, kPlayerDirector, kPlayerFlag, SequenceTriggerAudience::Activator );
        for ( int32 playerNumber = 1; playerNumber <= kMaxPlayerCount; ++playerNumber )
        {
            GameObject*    pPawnObject = manager.createGameObject( makePawnName( playerNumber ) );
            PawnComponent* pPawn       = pPawnObject != nullptr ? pPawnObject->addComponent<PawnComponent>() : nullptr;
            if ( pPawn != nullptr )
            {
                // 본보기 폰은 움직이지도 보지도 않는다(컷씬을 켜는 주인일 뿐이다) — 게임의 입력 맵이 없는 하니스 월드에서 축을 묻지 않는다.
                pPawn->setMoveAction( hashed_string{} );
                pPawn->setLookAction( hashed_string{} );
            }
            if ( pPawn == nullptr || world.isServer() == false )
                continue;
            // 언리얼 서버가 접속마다 PlayerController 를 세우는 자리 — 원격 조종자가 플레이어 상태를 들고 그 연결의 폰을 쥔다.
            RemoteControllerComponent* pRemote = RemoteControllerComponent::spawnForConnection( manager, makeControllerName( playerNumber ), playerNumber - 1, *pPawn );
            if ( pRemote != nullptr )
                (void)pRemote->getOwner().addComponent<PlayerStateComponent>();
        }
        if ( world.isServer() == false )
        {
            GameObject*                pLocal  = manager.createGameObject( hashed_string( kLocalName ) );
            PlayerControllerComponent* pPlayer = pLocal != nullptr ? pLocal->addComponent<PlayerControllerComponent>() : nullptr;
            GameObject*                pOwn    = manager.findGameObjectByName( makePawnName( world.getWorldIndex() ) );
            PawnComponent*             pPawn   = pOwn != nullptr ? pOwn->getComponent<PawnComponent>() : nullptr;
            if ( pPlayer != nullptr && pPawn != nullptr )
            {
                (void)pLocal->addComponent<PlayerStateComponent>();
                pPlayer->possess( *pPawn );
            }
        }
        GameObject* pNet = manager.createGameObject( hashed_string( kNetSessionName ) );
        if ( pNet != nullptr )
            (void)pNet->addComponent<SequenceNetSessionComponent>();
        return make_unique<SequenceNetSimulationSession>( world, _schedule );
    }

    bool SequenceNetSimulationGame::activateTrigger( NetSimulationWorld& world, const utf8* pTriggerName, int32 playerNumber )
    {
        GameObjectManager&        manager        = world.getObjectManager();
        GameObject*               pTriggerObject = manager.findGameObjectByName( hashed_string( pTriggerName ) );
        SequenceTriggerComponent* pTrigger       = pTriggerObject != nullptr ? pTriggerObject->getComponent<SequenceTriggerComponent>() : nullptr;
        const GameObject*         pPawn          = manager.findGameObjectByName( makePawnName( playerNumber ) );
        return pTrigger != nullptr && pTrigger->activate( pPawn );
    }

    SequencePlayerComponent* SequenceNetSimulationGame::findDirector( NetSimulationWorld& world, const utf8* pDirectorName )
    {
        GameObject* pDirector = world.getObjectManager().findGameObjectByName( hashed_string( pDirectorName ) );
        return pDirector != nullptr ? pDirector->getComponent<SequencePlayerComponent>() : nullptr;
    }

    SequenceNetSessionComponent* SequenceNetSimulationGame::findNetSession( NetSimulationWorld& world )
    {
        GameObject* pNet = world.getObjectManager().findGameObjectByName( hashed_string( kNetSessionName ) );
        return pNet != nullptr ? pNet->getComponent<SequenceNetSessionComponent>() : nullptr;
    }

    PlayerStateComponent* SequenceNetSimulationGame::findPlayerState( NetSimulationWorld& world, int32 playerNumber )
    {
        GameObject* pController = world.getObjectManager().findGameObjectByName( makeControllerName( playerNumber ) );
        return pController != nullptr ? pController->getComponent<PlayerStateComponent>() : nullptr;
    }
} // namespace sw

namespace sw::editor
{
    namespace
    {
        /** @brief 이 확장 모듈이 로드된 동안 본보기 게임을 한 프로세스 재생의 게임 목록에 등록합니다. 실제 게임은 자기 모듈에서 같은 줄로 등록한다. */
        const NetSimulationGameAutoRegister s_sequenceNetSimulationAutoRegister{ SequenceNetSimulationGame::kName, &SequenceNetSimulationGame::create };
    } // namespace
} // namespace sw::editor
