/**
 * @file HubDevCommands.cpp
 * @brief 허브 월드(`HubSimulationComponent`)와 카드 탁자(`HubCardTableComponent`)의 개발 명령(`hub.*`) · 감시 값(`Hub.*`)과 자동 플레이 스위치(`gv_hubAutoPlay`)입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/System/Config/GameAutoplay.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Data/Serialization/Layout/ReplicatedLayout.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Samples/Hub/CardTable/HubCardTableComponent.h"
#include "Game/Samples/Hub/Simulation/HubSimulationComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    // 자동 플레이 스위치다. 디렉터는 이 줄을 모르고 `GameModeComponent::isAutoPlayOn` 이 런타임 칸 `IGameAutoplayQuery` 로 읽는다(배포본은 씬 데이터 `_bAutoPlay` 뿐이다).
    SW_TEST_GLOBAL_VARIABLE( int32, gv_hubAutoPlay, 0, "Hub: 지금 씬의 디렉터가 자동 플레이한다 - 서부극은 기수를 가장 가까운 말에 태운다 (1=켜기)" );
    SW_GAME_AUTOPLAY( gv_hubAutoPlay, "Hub", "The active scene's game mode plays by itself (the western rider mounts the nearest horse)" );

    namespace
    {
        /** @brief 개발 명령과 감시 값입니다. 허브 컴포넌트는 활성 씬에서 찾습니다. */
        struct HubSimulationComponentDevInternal
        {
            /** @brief 허브 컴포넌트가 없을 때의 명령 답입니다. */
            static constexpr const utf8* kNoHubReply    = "hub: no connected hub client in the active scene";
            static constexpr uint32      kMaxFloodCount = 200; ///< 신뢰 창(256) 안 — 넘으면 상한이 아니라 연결이 끊긴다

            /** @brief 활성 씬의 연결된 허브 컴포넌트입니다. 없으면 nullptr 이고 부르는 쪽이 `kNoHubReply` 로 답한다. */
            [[nodiscard]] static HubSimulationComponent* findHub()
            {
                GameObjectManager* const pManager = game::ActiveSceneUtil::findActiveObjectManager();
                // 연결된 허브 클라이언트는 씬에 하나다 — 둘이면 오류로 명령을 보내지 않는다(등록 순서로 고르지 않는다).
                return pManager != nullptr ? pManager->getComponentRegistry().findUnique<HubSimulationComponent>( []( const HubSimulationComponent& hub )
                { return hub.getClient().isActive(); } )
                                           : nullptr;
            }

            [[nodiscard]] static bool parseID( const string& text, uint32& outID )
            {
                uint64 value = 0;
                if ( StringUtil::parseUint64( text, value ) == false || value > 0xFFFFFFFFull )
                    return false;
                outID = static_cast<uint32>( value );
                return true;
            }

            /** @brief 하나의 번호를 받는 행동 명령입니다. */
            static DevCommandResult runIDCommand( const vector<string>& listArgument, const utf8* pFunctionName )
            {
                uint32 targetID = 0;
                if ( parseID( listArgument[0], targetID ) == false )
                    return DevCommandFailure::invalidArguments();
                HubSimulationComponent* const pHub = findHub();
                if ( pHub == nullptr )
                    return DevCommandFailure::make( kNoHubReply );
                const uint32 sequence = pHub->getClient().callServerFunction( pFunctionName, { ReflectedValue::make( targetID ) } );
                return DevCommandReply::okFormat( "hub: %# %# sent (call %#)", pFunctionName, targetID, sequence );
            }

            static DevCommandResult runAttack( const vector<string>& listArgument ) { return runIDCommand( listArgument, "attackCreature" ); }
            static DevCommandResult runGather( const vector<string>& listArgument ) { return runIDCommand( listArgument, "gatherHerb" ); }
            static DevCommandResult runInvite( const vector<string>& listArgument ) { return runIDCommand( listArgument, "inviteToParty" ); }
            static DevCommandResult runAccept( const vector<string>& listArgument ) { return runIDCommand( listArgument, "acceptPartyInvite" ); }

            static DevCommandResult runLeave( const vector<string>& /*listArgument*/ )
            {
                HubSimulationComponent* const pHub = findHub();
                if ( pHub == nullptr )
                    return DevCommandFailure::make( kNoHubReply );
                return DevCommandReply::okFormat( "hub: leaveParty sent (call %#)", pHub->getClient().callServerFunction( "leaveParty", {} ) );
            }

            /** @brief 파티 떠나기를 한 프레임에 여러 번 부릅니다 — 서버의 호출률 상한을 넘겨 본다(파티가 없으면 진행은 바뀌지 않는다). */
            static DevCommandResult runFlood( const vector<string>& listArgument )
            {
                uint32 count = 0;
                if ( parseID( listArgument[0], count ) == false || count > kMaxFloodCount )
                    return DevCommandFailure::invalidArguments();
                HubSimulationComponent* const pHub = findHub();
                if ( pHub == nullptr )
                    return DevCommandFailure::make( kNoHubReply );
                for ( uint32 index = 0; index < count; ++index )
                {
                    (void)pHub->getClient().callServerFunction( "leaveParty", {} );
                }
                return DevCommandReply::okFormat( "hub: %# calls sent", count );
            }

            static DevCommandResult runStatus( const vector<string>& /*listArgument*/ )
            {
                const HubSimulationComponent* const pHub = findHub();
                if ( pHub == nullptr )
                    return DevCommandFailure::make( kNoHubReply );
                const HubPlayerController& agent = pHub->getClient().getPlayerController();
                DevCommandReply            reply = DevCommandReply::okFormat( "hub: avatar %# level %# experience %# coins %# herbs %# defeats %# party %# visible %#", agent._avatarID, agent._shownLevel,
                                                                              agent._shownExperience, agent._shownCoins, agent._shownHerbCount, agent._shownDefeatCount, agent._shownPartySize,
                                                                              pHub->getClient().getView().getNetObjectCount() );
                SW_LOG_INFO_ID( "Hub.Status", "[Hub] %#", reply.toString() );
                return reply;
            }

            /** @brief 첫 짐승(`HubSimulation::kPlacementIDBase`)의 복제된 체력입니다. 보이지 않거나 쓰러졌으면 값이 없습니다. */
            [[nodiscard]] static bool readFirstCreatureHealth( const HubSimulationComponent& hub, float64& outValue )
            {
                const MMONetObject* pNetObject = hub.getClient().isActive() ? hub.getClient().getView().findNetObject( HubSimulation::kPlacementIDBase ) : nullptr;
                if ( pNetObject == nullptr || pNetObject->_typeID != HubNetObjectTypeID::kCreature )
                    return false;
                BitReader         reader( pNetObject->_listState.data(), static_cast<int32>( pNetObject->_listState.size() ) );
                HubNetObjectState state;
                if ( ReplicatedLayout::readFull( reader, state, nullptr ) != LayoutReadResult::Ok )
                    return false;
                outValue = static_cast<float64>( state._stateValue );
                return true;
            }

            /**
             * @brief 서버가 알린 공격 재사용 대기의 끝 틱을 월드의 서버 시계가 지났으면 1 입니다. 시나리오가 다음 공격을 이 값으로 기다린다.
             * @details 대기는 서버의 게임 시간이라 실제 시간으로 재면 서버가 밀리거나 멈춘 만큼 어긋난다. 클라이언트의 시계 추정은 받은 틱보다 `NetClock::kMaxLeadSeconds` 까지 앞설 수 있어 그만큼을 뺀다 —
             *          그 틱은 서버가 이미 지난 틱이다.
             */
            [[nodiscard]] static bool readAttackReady( const HubSimulationComponent& hub, float64& outValue )
            {
                const SceneNetContext* const pLink = SceneNetContextSubsystem::findBoundFor( hub );
                if ( hub.getClient().isActive() == false || pLink == nullptr )
                    return false;
                const HubPlayerController& agent     = hub.getClient().getPlayerController();
                const NetClock&            clock     = pLink->_pRouter->getWorldClock();
                const float64              leadTicks = NetClock::kMaxLeadSeconds.toSeconds() / static_cast<float64>( NetClock::kTickStep );
                const bool                 bReady    = agent._resultCount == 0 || clock.getServerTick() - leadTicks >= static_cast<float64>( agent._attackReadyTick );
                outValue                             = bReady ? 1.0 : 0.0;
                return true;
            }
        };

        /** @brief 카드 탁자 개발 명령입니다. 탁자는 활성 씬에서 찾습니다. */
        struct HubCardTableDevInternal
        {
            [[nodiscard]] static HubCardTableComponent* findTable()
            {
                GameObjectManager* const pManager = game::ActiveSceneUtil::findActiveObjectManager();
                return pManager != nullptr ? HubCardTableComponent::findClientTable( *pManager ) : nullptr;
            }

            static DevCommandResult runCards( const vector<string>& listArgument )
            {
                const string& verb        = listArgument[0];
                const bool    bJoin       = verb == "join";
                const bool    bChoose     = verb == "choose";
                const bool    bPlainVerb  = VectorUtil::contains( vector<string_view>{ "leave", "play", "draw", "auto" }, string_view( verb ) );
                const bool    bKnownVerb  = bJoin || bChoose || bPlainVerb;
                const bool    bWrongCount = bChoose ? listArgument.size() != 2 : ( bPlainVerb && listArgument.size() != 1 );
                if ( bKnownVerb == false || bWrongCount )
                    return DevCommandFailure::invalidArguments();
                // join 의 게임 종류는 열거자 이름 그대로다(없으면 셰딩 카드 게임).
                const optional<HubCardGameType> type = bJoin && listArgument.size() > 1 ? tryParseEnum<HubCardGameType>( listArgument[1] ) : optional<HubCardGameType>( HubCardGameType::Shedding );
                if ( type.has_value() == false )
                    return DevCommandFailure::invalidArguments();
                HubCardTableComponent* const pTable = findTable();
                if ( pTable == nullptr )
                    return DevCommandFailure::make( "hub.cards: no connected card table in the active scene" );
                bool bSent = false;
                if ( bJoin )
                    bSent = pTable->requestSeat( *type );
                else if ( bChoose )
                    bSent = pTable->requestChoice( hashed_string( listArgument[1] ) );
                else if ( verb == "leave" )
                    bSent = pTable->requestLeave();
                else if ( verb == "auto" )
                    bSent = pTable->requestAutoPlay();
                else
                    bSent = pTable->requestPlay( verb == "draw" );
                if ( bSent == false )
                    return DevCommandFailure::make( "hub.cards: refused - already seated, not seated, no game yet, or the choice is not offered now" );
                return DevCommandReply::ok( "hub.cards: sent" );
            }
        };
    } // namespace

    SW_DEV_COMMAND( HubAttack, "hub.attack", "hub.attack <creatureID>", "Ask the hub server to strike a creature (ids start at 100000 in spawn order)", &HubSimulationComponentDevInternal::runAttack );
    SW_DEV_COMMAND( HubGather, "hub.gather", "hub.gather <herbID>", "Ask the hub server to gather a herb", &HubSimulationComponentDevInternal::runGather );
    SW_DEV_COMMAND( HubInvite, "hub.invite", "hub.invite <avatarID>", "Invite another avatar to this avatar's party", &HubSimulationComponentDevInternal::runInvite );
    SW_DEV_COMMAND( HubAccept, "hub.accept", "hub.accept <leaderAvatarID>", "Accept the party invite of an avatar", &HubSimulationComponentDevInternal::runAccept );
    SW_DEV_COMMAND( HubLeave, "hub.leave", "hub.leave", "Leave the party", &HubSimulationComponentDevInternal::runLeave );
    SW_DEV_COMMAND( HubFlood, "hub.flood", "hub.flood <count>", "Call the hub server many times in one frame to go over its call rate limit", &HubSimulationComponentDevInternal::runFlood );
    SW_DEV_COMMAND( HubStatus, "hub.status", "hub.status", "Show the progress the hub server last sent", &HubSimulationComponentDevInternal::runStatus );

    // 서버가 알린 값 · 바닥 자리 감시 값은 그 컴포넌트의 `FUNCTION( Watch )` 다. 아래 둘은 감시 값만 쓰는 계산이라 여기 둔다.
    // 첫 짐승 체력은 복제 바이트를 풀어 읽고, 공격 준비는 서버 시계 추정의 앞섬을 뺀다.
    SW_AUTOMATION_COMPONENT_WATCH( hubFirstCreatureHealth, "Hub.FirstCreatureHealth", "Replicated health of creature 100000 (no value while felled or unseen)", HubSimulationComponent,
                                   &HubSimulationComponentDevInternal::readFirstCreatureHealth, Simulation );
    SW_AUTOMATION_COMPONENT_WATCH( hubAttackReady, "Hub.AttackReady", "1 once the world's server clock is past the attack cooldown the server last sent", HubSimulationComponent,
                                   &HubSimulationComponentDevInternal::readAttackReady, Simulation );

    SW_DEV_COMMAND( HubCards, "hub.cards", "hub.cards join [Shedding|Matgo|Poker] | leave | play | draw | choose <Go|Stop|Fold|Check|Call|Raise|AllIn> | auto",
                    "Sit at (shedding game by default) or leave a card table of the connected hub, play the server-offered default action (first legal card, Go, check or call), take the alternate (draw, Stop, fold), choose one offered action, or play the default action every turn until the game is over", &HubCardTableDevInternal::runCards );
} // namespace sw
