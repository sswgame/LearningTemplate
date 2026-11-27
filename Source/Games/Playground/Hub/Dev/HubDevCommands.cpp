/**
 * @file HubDevCommands.cpp
 * @brief 허브 월드(`HubSimulationComponent`)와 카드 탁자(`HubCardTableComponent`)의 개발 명령(`hub.*`)입니다(감시 값은 HubWatches.cpp). `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Serialization/BitStream.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Console/DevCommandRegistry.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/GameObject/Subsystem/SceneNetLink.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneManager.h"
#include "Engine/Serialization/Layout/ReplicatedLayout.h"

#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

#include "Games/Playground/Hub/HubCardTableComponent.h"
#include "Games/Playground/Hub/HubPawnReplicationComponent.h"
#include "Games/Playground/Hub/HubSimulationComponent.h"

namespace sw
{
    namespace
    {
        /** @brief 허브 개발 명령입니다. 허브 컴포넌트는 활성 씬에서 찾습니다. */
        struct HubDevCommandsInternal
        {
            /** @brief 허브 컴포넌트가 없을 때의 명령 답입니다. */
            static constexpr const utf8* kNoHubReply = "hub: no connected hub client in the active scene";

            /** @brief 활성 씬의 연결된 허브 컴포넌트입니다. 없으면 nullptr 이고 부르는 쪽이 `kNoHubReply` 로 답한다. */
            [[nodiscard]] static HubSimulationComponent* findHub()
            {
                const SceneManager* const pScenes  = game::findSubsystem<SceneManager>();
                const Scene* const        pScene   = pScenes != nullptr ? pScenes->getActiveScene() : nullptr;
                GameObjectManager* const  pManager = pScene != nullptr ? pScene->getObjectManager() : nullptr;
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
            static bool runIDCommand( const vector<string>& listArgument, string& outReply, const utf8* pFunctionName )
            {
                uint32 targetID = 0;
                if ( listArgument.size() != 1 || parseID( listArgument[0], targetID ) == false )
                    return false;
                HubSimulationComponent* const pHub = findHub();
                if ( pHub == nullptr )
                {
                    outReply = kNoHubReply;
                    return true;
                }
                const uint32                             sequence = pHub->getClient().callServerFunction( pFunctionName, { ReflectedValue::make( targetID ) } );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "hub: %# %# sent (call %#)", pFunctionName, targetID, sequence );
                outReply = string( replyBuilder.view() );
                return true;
            }

            static bool runAttack( const vector<string>& listArgument, string& outReply ) { return runIDCommand( listArgument, outReply, "attackCreature" ); }
            static bool runGather( const vector<string>& listArgument, string& outReply ) { return runIDCommand( listArgument, outReply, "gatherHerb" ); }
            static bool runInvite( const vector<string>& listArgument, string& outReply ) { return runIDCommand( listArgument, outReply, "inviteToParty" ); }
            static bool runAccept( const vector<string>& listArgument, string& outReply ) { return runIDCommand( listArgument, outReply, "acceptPartyInvite" ); }

            static bool runLeave( const vector<string>& listArgument, string& outReply )
            {
                if ( listArgument.empty() == false )
                    return false;
                HubSimulationComponent* const pHub = findHub();
                if ( pHub == nullptr )
                {
                    outReply = kNoHubReply;
                    return true;
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "hub: leaveParty sent (call %#)", pHub->getClient().callServerFunction( "leaveParty", {} ) );
                outReply = string( replyBuilder.view() );
                return true;
            }

            static bool runStatus( const vector<string>& listArgument, string& outReply )
            {
                if ( listArgument.empty() == false )
                    return false;
                const HubSimulationComponent* const pHub = findHub();
                if ( pHub == nullptr )
                {
                    outReply = kNoHubReply;
                    return true;
                }
                const HubAvatarAgent&                    agent = pHub->getClient().getAgent();
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "hub: avatar %# level %# experience %# coins %# herbs %# defeats %# party %# visible %#", agent._avatarID, agent._shownLevel, agent._shownExperience,
                                           agent._shownCoins, agent._shownHerbCount, agent._shownDefeatCount, agent._shownPartySize, pHub->getClient().getView().getEntityCount() );
                outReply = string( replyBuilder.view() );
                SW_LOG_INFO_ID( "Hub.Status", "[Hub] %#", outReply.c_str() );
                return true;
            }
        };

        /** @brief 카드 탁자 개발 명령입니다. 탁자는 활성 씬에서 찾습니다. */
        struct HubCardTableDevCommandsInternal
        {
            [[nodiscard]] static HubCardTableComponent* findTable()
            {
                const SceneManager* const pScenes  = game::findSubsystem<SceneManager>();
                const Scene* const        pScene   = pScenes != nullptr ? pScenes->getActiveScene() : nullptr;
                GameObjectManager* const  pManager = pScene != nullptr ? pScene->getObjectManager() : nullptr;
                return pManager != nullptr ? HubCardTableComponent::findClientTable( *pManager ) : nullptr;
            }

            static bool runCards( const vector<string>& listArgument, string& outReply )
            {
                if ( listArgument.size() != 1 || ( listArgument[0] != "join" && listArgument[0] != "leave" && listArgument[0] != "play" && listArgument[0] != "draw" ) )
                    return false;
                HubCardTableComponent* const pTable = findTable();
                if ( pTable == nullptr )
                {
                    outReply = "hub.cards: no connected card table in the active scene";
                    return true;
                }
                bool bSent = false;
                if ( listArgument[0] == "join" )
                    bSent = pTable->requestSeat();
                else if ( listArgument[0] == "leave" )
                    bSent = pTable->requestLeave();
                else
                    bSent = pTable->requestPlay( listArgument[0] == "draw" );
                outReply = bSent ? "hub.cards: sent" : "hub.cards: refused - already seated, not seated, or no game yet";
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( HubAttack, "hub.attack", "hub.attack <creatureID>", "Ask the hub server to strike a creature (ids start at 100000 in spawn order)", &HubDevCommandsInternal::runAttack );
    SW_DEV_COMMAND( HubGather, "hub.gather", "hub.gather <herbID>", "Ask the hub server to gather a herb", &HubDevCommandsInternal::runGather );
    SW_DEV_COMMAND( HubInvite, "hub.invite", "hub.invite <avatarID>", "Invite another avatar to this avatar's party", &HubDevCommandsInternal::runInvite );
    SW_DEV_COMMAND( HubAccept, "hub.accept", "hub.accept <leaderAvatarID>", "Accept the party invite of an avatar", &HubDevCommandsInternal::runAccept );
    SW_DEV_COMMAND( HubLeave, "hub.leave", "hub.leave", "Leave the party", &HubDevCommandsInternal::runLeave );
    SW_DEV_COMMAND( HubStatus, "hub.status", "hub.status", "Show the progress the hub server last sent", &HubDevCommandsInternal::runStatus );

    SW_DEV_COMMAND( HubCards, "hub.cards", "hub.cards join | leave | play | draw", "Sit at or leave a card table of the connected hub, play the first legal card (draw without one), or draw", &HubCardTableDevCommandsInternal::runCards );
} // namespace sw
