/**
 * @file HubWatches.cpp
 * @brief 허브 월드(`HubSimulationComponent`) · 카드 탁자(`HubCardTableComponent`) · 폰 복제(`HubPawnReplicationComponent`)의 감시 값(`Hub.*`)입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Serialization/BitStream.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Automation/Watch/AutomationComponentWatch.h"
#include "Engine/Automation/Watch/AutomationWatch.h"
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
        /** @brief 허브 감시 값입니다. 클라이언트가 서버에서 받은 값을 읽습니다. */
        struct HubWatchesInternal
        {
            /** @brief 클라이언트가 서버의 값을 받았을 때만 값이 있습니다(받기 전에는 "값 없음" — 0 과 구분한다). */
            static const HubAvatarAgent* findShownAgent( const HubSimulationComponent& hub )
            {
                const HubAvatarAgent& agent = hub.getClient().getAgent();
                return hub.getClient().isActive() && agent._avatarID != 0 ? &agent : nullptr;
            }

            [[nodiscard]] static bool readAvatarID( const HubSimulationComponent& hub, float64& outValue )
            {
                const HubAvatarAgent* pAgent = findShownAgent( hub );
                outValue                     = pAgent != nullptr ? static_cast<float64>( pAgent->_avatarID ) : 0.0;
                return pAgent != nullptr;
            }

            [[nodiscard]] static bool readLevel( const HubSimulationComponent& hub, float64& outValue )
            {
                const HubAvatarAgent* pAgent = findShownAgent( hub );
                outValue                     = pAgent != nullptr ? static_cast<float64>( pAgent->_shownLevel ) : 0.0;
                return pAgent != nullptr;
            }

            [[nodiscard]] static bool readExperience( const HubSimulationComponent& hub, float64& outValue )
            {
                const HubAvatarAgent* pAgent = findShownAgent( hub );
                outValue                     = pAgent != nullptr ? static_cast<float64>( pAgent->_shownExperience ) : 0.0;
                return pAgent != nullptr;
            }

            [[nodiscard]] static bool readCoins( const HubSimulationComponent& hub, float64& outValue )
            {
                const HubAvatarAgent* pAgent = findShownAgent( hub );
                outValue                     = pAgent != nullptr ? static_cast<float64>( pAgent->_shownCoins ) : 0.0;
                return pAgent != nullptr;
            }

            [[nodiscard]] static bool readHerbs( const HubSimulationComponent& hub, float64& outValue )
            {
                const HubAvatarAgent* pAgent = findShownAgent( hub );
                outValue                     = pAgent != nullptr ? static_cast<float64>( pAgent->_shownHerbCount ) : 0.0;
                return pAgent != nullptr;
            }

            [[nodiscard]] static bool readDefeats( const HubSimulationComponent& hub, float64& outValue )
            {
                const HubAvatarAgent* pAgent = findShownAgent( hub );
                outValue                     = pAgent != nullptr ? static_cast<float64>( pAgent->_shownDefeatCount ) : 0.0;
                return pAgent != nullptr;
            }

            [[nodiscard]] static bool readPartySize( const HubSimulationComponent& hub, float64& outValue )
            {
                const HubAvatarAgent* pAgent = findShownAgent( hub );
                outValue                     = pAgent != nullptr ? static_cast<float64>( pAgent->_shownPartySize ) : 0.0;
                return pAgent != nullptr;
            }

            [[nodiscard]] static bool readResultCount( const HubSimulationComponent& hub, float64& outValue )
            {
                outValue = static_cast<float64>( hub.getClient().getAgent()._resultCount );
                return hub.getClient().isActive();
            }

            [[nodiscard]] static bool readLastResult( const HubSimulationComponent& hub, AutomationWatchValue& outValue )
            {
                outValue.setEnum( hub.getClient().getAgent()._lastResult );
                return hub.getClient().isActive() && hub.getClient().getAgent()._resultCount > 0;
            }

            [[nodiscard]] static bool readVisibleEntities( const HubSimulationComponent& hub, float64& outValue )
            {
                outValue = static_cast<float64>( hub.getClient().getView().getEntityCount() );
                return hub.getClient().isActive();
            }

            /** @brief 첫 짐승(`HubSimulation::kPlacementIDBase`)의 복제된 체력입니다. 보이지 않거나 쓰러졌으면 값이 없습니다. */
            [[nodiscard]] static bool readFirstCreatureHealth( const HubSimulationComponent& hub, float64& outValue )
            {
                const MMOEntity* pEntity = hub.getClient().isActive() ? hub.getClient().getView().findEntity( HubSimulation::kPlacementIDBase ) : nullptr;
                if ( pEntity == nullptr )
                    return false;
                BitReader         reader( pEntity->_listState.data(), static_cast<int32>( pEntity->_listState.size() ) );
                HubEntityNetState state;
                if ( ReplicatedLayout::readFull( reader, state, nullptr ) != LayoutReadResult::Ok || state._typeID != HubEntityType::kCreature )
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
                const NetLinkValue* const pLink = SceneNetLink::findBoundFor( hub );
                if ( hub.getClient().isActive() == false || pLink == nullptr )
                    return false;
                const HubAvatarAgent& agent     = hub.getClient().getAgent();
                const NetClock&       clock     = pLink->_pRouter->getWorldClock();
                const float64         leadTicks = static_cast<float64>( NetClock::kMaxLeadSeconds / NetClock::kTickSeconds );
                const bool            bReady    = agent._resultCount == 0 || clock.getServerTick() - leadTicks >= static_cast<float64>( agent._attackReadyTick );
                outValue                        = bReady ? 1.0 : 0.0;
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_GETTER_WATCH( hubRulesValid, "Hub.RulesValid", "1 when the scene's hub rules build a valid hub", HubSimulationComponent, &HubSimulationComponent::getRulesValid );
    SW_AUTOMATION_GETTER_WATCH( hubNetRole, "Hub.NetRole", "HubNetRole name of this process", HubSimulationComponent, &HubSimulationComponent::getNetRole );
    SW_AUTOMATION_COMPONENT_WATCH( hubAvatarID, "Hub.AvatarID", "Avatar id the server gave this client", HubSimulationComponent, &HubWatchesInternal::readAvatarID );
    SW_AUTOMATION_COMPONENT_WATCH( hubLevel, "Hub.Level", "Level the server last sent", HubSimulationComponent, &HubWatchesInternal::readLevel );
    SW_AUTOMATION_COMPONENT_WATCH( hubExperience, "Hub.Experience", "Experience the server last sent", HubSimulationComponent, &HubWatchesInternal::readExperience );
    SW_AUTOMATION_COMPONENT_WATCH( hubCoins, "Hub.Coins", "Coins the server last sent", HubSimulationComponent, &HubWatchesInternal::readCoins );
    SW_AUTOMATION_COMPONENT_WATCH( hubHerbs, "Hub.Herbs", "Herbs gathered, as the server last sent", HubSimulationComponent, &HubWatchesInternal::readHerbs );
    SW_AUTOMATION_COMPONENT_WATCH( hubDefeats, "Hub.Defeats", "Creatures felled, as the server last sent", HubSimulationComponent, &HubWatchesInternal::readDefeats );
    SW_AUTOMATION_COMPONENT_WATCH( hubPartySize, "Hub.PartySize", "Party size the server last sent (1 alone)", HubSimulationComponent, &HubWatchesInternal::readPartySize );
    SW_AUTOMATION_COMPONENT_WATCH( hubResultCount, "Hub.ResultCount", "Action results the server sent", HubSimulationComponent, &HubWatchesInternal::readResultCount );
    SW_AUTOMATION_COMPONENT_WATCH( hubLastResult, "Hub.LastResult", "HubActionResult name of the last action result the server sent", HubSimulationComponent, &HubWatchesInternal::readLastResult );
    SW_AUTOMATION_COMPONENT_WATCH( hubVisibleEntities, "Hub.VisibleEntities", "Creatures, herbs and avatars the MMO replication shows this client", HubSimulationComponent,
                                   &HubWatchesInternal::readVisibleEntities );
    SW_AUTOMATION_COMPONENT_WATCH( hubFirstCreatureHealth, "Hub.FirstCreatureHealth", "Replicated health of creature 100000 (no value while felled or unseen)", HubSimulationComponent,
                                   &HubWatchesInternal::readFirstCreatureHealth );
    SW_AUTOMATION_COMPONENT_WATCH( hubAttackReady, "Hub.AttackReady", "1 once the world's server clock is past the attack cooldown the server last sent", HubSimulationComponent,
                                   &HubWatchesInternal::readAttackReady );

    SW_AUTOMATION_GETTER_WATCH( hubCardsSeat, "Hub.CardsSeat", "Seat at the card table (-1 without one)", HubCardTableComponent, &HubCardTableComponent::getSeat );
    SW_AUTOMATION_GETTER_WATCH( hubCardsStarted, "Hub.CardsStarted", "1 once both seats of the card table are taken", HubCardTableComponent, &HubCardTableComponent::getStartedValue );
    SW_AUTOMATION_GETTER_WATCH( hubCardsMyTurn, "Hub.CardsMyTurn", "1 while it is this client's turn at the card table", HubCardTableComponent, &HubCardTableComponent::getMyTurnValue );
    SW_AUTOMATION_GETTER_WATCH( hubCardsHand, "Hub.CardsHand", "Cards in this client's hand as dealt by the server", HubCardTableComponent, &HubCardTableComponent::getHandCount );
    SW_AUTOMATION_GETTER_WATCH( hubCardsOpponentHand, "Hub.CardsOpponentHand", "Number of cards the other seat holds (the cards themselves never reach this client)", HubCardTableComponent, &HubCardTableComponent::getOpponentCardCount );
    SW_AUTOMATION_GETTER_WATCH( hubCardsHUDShown, "Hub.CardsHUDShown", "1 while the HUD shows the hand dealt by the server", HubCardTableComponent, &HubCardTableComponent::getHUDShownValue );
    SW_AUTOMATION_GETTER_WATCH( hubCardsActions, "Hub.CardsActions", "Actions the server applied at this client's card table", HubCardTableComponent, &HubCardTableComponent::getActionCount );
    SW_AUTOMATION_GETTER_WATCH( hubCardsRejected, "Hub.CardsRejected", "Actions of this client the card table refused", HubCardTableComponent, &HubCardTableComponent::getRejectedCount );
} // namespace sw

namespace sw
{
    namespace
    {
        struct HubPawnReplicationWatchesInternal
        {
            // 바닥 기준의 자리 — 두 클라이언트 시나리오가 `<Record>` 로 보고에 남기고 `Scripts login-connect-session mmo` 가 견준다(한쪽의 자기 자리와 다른 쪽이 본 자리). 바닥 위가 아니면 값이 없다.
            [[nodiscard]] static bool readFloorX( const HubPawnReplicationComponent& component, float64& outValue )
            {
                outValue = static_cast<float64>( component.getFloorLocalPosition()._x );
                return component.getFloorNumber() != 0;
            }
            [[nodiscard]] static bool readFloorZ( const HubPawnReplicationComponent& component, float64& outValue )
            {
                outValue = static_cast<float64>( component.getFloorLocalPosition()._z );
                return component.getFloorNumber() != 0;
            }
            [[nodiscard]] static bool readRemoteFloorX( const HubPawnReplicationComponent& component, float64& outValue )
            {
                outValue = static_cast<float64>( component.getRemoteFloorLocalPosition()._x );
                return component.getRemoteFloorNumber() != 0;
            }
            [[nodiscard]] static bool readRemoteFloorZ( const HubPawnReplicationComponent& component, float64& outValue )
            {
                outValue = static_cast<float64>( component.getRemoteFloorLocalPosition()._z );
                return component.getRemoteFloorNumber() != 0;
            }
        };
    } // namespace

    SW_AUTOMATION_GETTER_WATCH( hubPawnFloorSlip, "Hub.PawnFloorSlip", "Distance the own pawn slid on the moving floor it stands on (metres)", HubPawnReplicationComponent, &HubPawnReplicationComponent::getFloorSlip );
    SW_AUTOMATION_GETTER_WATCH( hubPawnFloor, "Hub.PawnFloor", "Number of the moving floor the own pawn stands on (0 none)", HubPawnReplicationComponent, &HubPawnReplicationComponent::getFloorNumber );
    SW_AUTOMATION_GETTER_WATCH( hubRemotePawnFloor, "Hub.RemotePawnFloor", "Number of the moving floor another player's pawn is shown standing on (0 none)", HubPawnReplicationComponent, &HubPawnReplicationComponent::getRemoteFloorNumber );
    SW_AUTOMATION_COMPONENT_WATCH( hubPawnFloorX, "Hub.PawnFloorX", "Own pawn's X on the moving floor it stands on (floor space; no value off the floor)", HubPawnReplicationComponent, &HubPawnReplicationWatchesInternal::readFloorX );
    SW_AUTOMATION_COMPONENT_WATCH( hubPawnFloorZ, "Hub.PawnFloorZ", "Own pawn's Z on the moving floor it stands on (floor space; no value off the floor)", HubPawnReplicationComponent, &HubPawnReplicationWatchesInternal::readFloorZ );
    SW_AUTOMATION_COMPONENT_WATCH( hubRemotePawnFloorX, "Hub.RemotePawnFloorX", "Another player's shown X on the moving floor (floor space; no value off the floor)", HubPawnReplicationComponent, &HubPawnReplicationWatchesInternal::readRemoteFloorX );
    SW_AUTOMATION_COMPONENT_WATCH( hubRemotePawnFloorZ, "Hub.RemotePawnFloorZ", "Another player's shown Z on the moving floor (floor space; no value off the floor)", HubPawnReplicationComponent, &HubPawnReplicationWatchesInternal::readRemoteFloorZ );
    SW_AUTOMATION_GETTER_WATCH( hubPawnPredicted, "Hub.PawnPredicted", "1 while this client predicts its own pawn", HubPawnReplicationComponent, &HubPawnReplicationComponent::getPredictedValue );
    SW_AUTOMATION_GETTER_WATCH( hubPawnCorrections, "Hub.PawnCorrections", "Times the server state rewound the predicted pawn", HubPawnReplicationComponent,
                                &HubPawnReplicationComponent::getCorrectionCount );
} // namespace sw
