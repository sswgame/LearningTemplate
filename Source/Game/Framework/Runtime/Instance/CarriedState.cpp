#include "pch.h"

#include "Game/Framework/Runtime/Instance/CarriedState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/ObjectIDRemap.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Behavior/FlagRegistry.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneLinkTransform.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/TeleportTriggerComponent.h"

namespace sw
{
    namespace
    {
        /** @brief 표 @p flags 에 든 파티 플래그입니다. 파티가 없는 플레이어의 표에는 제 플래그가 함께 들어 있다. */
        vector<GameFlagEntry> collectPartyFlags( const GameFlags& flags )
        {
            vector<GameFlagEntry> listEntry;
            flags.fillEntries( listEntry );
            VectorUtil::removeIf( listEntry, []( const GameFlagEntry& entry )
            { return FlagRegistry::findScope( entry._name ) != FlagScope::Party; } );
            return listEntry;
        }
    } // namespace

    CarriedState::CarriedState()
        : _flagBytes{}
        , _clockBytes{}
        , _listPartyFlags{}
        , _listPlayer{}
        , _bProgress{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    bool CarriedState::capture( const GameObjectManager& manager, bool bProgress, bool bPlayer )
    {
        *this                            = CarriedState{};
        GameStateComponent* const pState = bProgress ? GameStateComponent::findOpen( &manager ) : nullptr;
        bool                      bOk    = true;
        if ( pState != nullptr )
        {
            _bProgress = SW_TRUE;
            bOk        = StateIO::writeBytes( pState->getFlags(), _flagBytes ) && StateIO::writeBytes( pState->getClock(), _clockBytes );
            for ( const PlayerControllerComponent* const pPlayer : manager.getComponentRegistry().getAll<PlayerControllerComponent>() )
            {
                const GameFlags* const pPartyFlags = pPlayer != nullptr ? pState->findOpenFlags( FlagScope::Party, &pPlayer->getOwner() ) : nullptr;
                if ( pPartyFlags == nullptr )
                    continue; // 파티도 플레이어 상태도 없는 조종자다
                GameFlags partyFlags{ FlagScope::Party };
                for ( const GameFlagEntry& entry : collectPartyFlags( *pPartyFlags ) )
                {
                    partyFlags.setFlag( entry._name, entry._value );
                }
                CarriedPartyFlags& party = _listPartyFlags.emplace_back();
                party._playerIndex       = pPlayer->getPlayerIndex();
                bOk                      = StateIO::writeBytes( partyFlags, party._flagBytes ) && bOk;
            }
        }
        if ( bPlayer )
        {
            for ( const PlayerControllerComponent* const pPlayer : manager.getComponentRegistry().getAll<PlayerControllerComponent>() )
            {
                if ( pPlayer == nullptr )
                    continue;
                CarriedPlayer&             player = _listPlayer.emplace_back();
                const PawnComponent* const pPawn  = pPlayer->findPawn();
                player._playerIndex               = pPlayer->getPlayerIndex();
                player._controllerID              = pPlayer->getOwner().getObjectID();
                bOk                               = ComponentStateCodec::captureObject( pPlayer->getOwner(), player._controllerState ) && bOk;
                if ( pPawn == nullptr )
                    continue;
                player._pawnID = pPawn->getOwner().getObjectID();
                bOk            = ComponentStateCodec::captureObject( pPawn->getOwner(), player._pawnState ) && bOk;
            }
        }
        if ( bOk )
            return true;
        SW_LOG_ERROR_ID( "CarriedState.CaptureFailed", "떠나는 씬의 진행 · 플레이어 상태를 쓰지 못했습니다 - 아무것도 데려가지 않습니다" );
        *this = CarriedState{};
        return false;
    }

    bool CarriedState::apply( GameObjectManager& manager, TeleportType teleport ) const
    {
        // 씬에 놓인 폰(`autoPossess`)의 조종자는 첫 틱에 선다 — 막 시작한 씬이라 그 틱이 아직 없었다.
        ControlSystem* const pControlSystem = ControlSystem::find( manager );
        if ( pControlSystem != nullptr )
            pControlSystem->autoPossess( manager );
        bool bOk = applyProgress( manager );
        for ( const CarriedPlayer& player : _listPlayer )
        {
            bOk = applyPlayer( manager, player, teleport ) && bOk;
        }
        for ( const CarriedPartyFlags& party : _listPartyFlags )
        {
            bOk = applyPartyFlags( manager, party ) && bOk;
        }
        return bOk;
    }

    bool CarriedState::applyPartyFlags( const GameObjectManager& manager, const CarriedPartyFlags& party ) const
    {
        GameFlags  carried{ FlagScope::Party }; // 범위는 바이트에 없어 가진 쪽이 정한다 — 빈 값으로 바꿔 놓고 읽는 `StateIO::readBytes` 는 쓰지 않는다
        Archive    flagArchive( party._flagBytes.data(), party._flagBytes.size() );
        const bool bRead = carried.readState( flagArchive );
        // 받을 판 상태가 없는 것은 `applyProgress` 가 알렸다. 플레이어나 그 상태가 없으면 데려온 것이 있을 때만 잃는 것이다.
        GameStateComponent* const              pState  = GameStateComponent::findOpen( &manager );
        const PlayerControllerComponent* const pPlayer = ControlSystem::findPlayerController( manager, party._playerIndex );
        GameFlags* const                       pFlags  = pState != nullptr && pPlayer != nullptr ? pState->findOpenFlags( FlagScope::Party, &pPlayer->getOwner() ) : nullptr;
        if ( bRead == false || pFlags == nullptr )
        {
            const bool bNothingLost = bRead && carried.getCount() == 0;
            if ( bNothingLost == false )
                SW_LOG_ERROR_ID( "CarriedState.PartyFlagsLost", "도착한 씬에 플레이어 %# 의 파티 플래그를 받을 표가 없어 얹지 못했습니다 - 조종자에 플레이어 상태를 두십시오", party._playerIndex );
            return bNothingLost;
        }
        for ( const GameFlagEntry& entry : collectPartyFlags( *pFlags ) )
        {
            (void)pFlags->clearFlag( entry._name ); // 데려온 것이 모두다 — 떠난 곳에서 끈 플래그가 다시 켜지지 않는다
        }
        for ( const GameFlagEntry& entry : collectPartyFlags( carried ) )
        {
            pFlags->setFlag( entry._name, entry._value );
        }
        return true;
    }

    bool CarriedState::applyProgress( const GameObjectManager& manager ) const
    {
        if ( _bProgress == SW_FALSE )
            return true;
        GameStateComponent* const pState = GameStateComponent::findOpen( &manager );
        if ( pState == nullptr )
        {
            SW_LOG_ERROR_ID( "CarriedState.NoGameState", "도착한 씬에 열린 판 상태가 없어 진행 플래그 · 시계를 얹지 못했습니다 - 월드에 carryProgress=\"false\" 를 적거나 씬에 판 상태를 두십시오" );
            return false;
        }
        Archive    flagArchive( _flagBytes.data(), _flagBytes.size() );
        Archive    clockArchive( _clockBytes.data(), _clockBytes.size() );
        const bool bFlagsRead = pState->getFlags().readState( flagArchive );
        const bool bClockRead = pState->getClock().readState( clockArchive );
        if ( bFlagsRead && bClockRead )
            return true;
        SW_LOG_ERROR_ID( "CarriedState.ProgressRefused", "도착한 씬이 데려온 진행을 거절했습니다(플래그 %#, 시계 %#) - 두 씬의 하루 길이가 같은지 보십시오", bFlagsRead, bClockRead );
        return false;
    }

    bool CarriedState::applyPlayer( const GameObjectManager& manager, const CarriedPlayer& player, TeleportType teleport ) const
    {
        PlayerControllerComponent* const pController = ControlSystem::findPlayerController( manager, player._playerIndex );
        PawnComponent* const             pPawn       = pController != nullptr ? pController->findPawn() : nullptr;
        const bool                       bPawnLost   = player._pawnID != 0 && pPawn == nullptr;
        if ( pController == nullptr || bPawnLost )
        {
            SW_LOG_ERROR_ID( "CarriedState.NoPlayer", "도착한 씬에 플레이어 %# 의 조종자나 폰이 없어 상태를 얹지 못했습니다 - 월드에 carryPlayer=\"false\" 를 적거나 씬에 플레이어를 두십시오", player._playerIndex );
            return false;
        }
        const shared_ptr<ObjectIDRemap> pRemap     = make_shared<ObjectIDRemap>(); // 떠난 씬의 다른 오브젝트를 가리키던 참조는 0 이 된다
        pRemap->_mapObjectID[player._controllerID] = pController->getOwner().getObjectID();
        if ( player._pawnID != 0 )
            pRemap->_mapObjectID[player._pawnID] = pPawn->getOwner().getObjectID();
        ComponentStateCodec::restoreObject( pController->getOwner(), player._controllerState, pRemap );
        if ( player._pawnID == 0 )
            return true;
        // 강체 · 이동 상태에는 떠난 씬의 자리와 속도가 실려 있다 — 자리는 도착한 씬에서 서 있던 곳으로 되돌리고, 속도는 @p teleport 가 정한다.
        SceneComponent* const pRoot    = pPawn->getOwner().getPrimarySceneComponent();
        const float3          position = pRoot != nullptr ? pRoot->getWorldPosition() : float3{};
        ComponentStateCodec::restoreObject( pPawn->getOwner(), player._pawnState, pRemap );
        if ( pRoot != nullptr )
            pRoot->teleportTo( position, teleport );
        return true;
    }

    bool CarriedState::placePlayersAt( GameObjectManager& manager, const GameObject& entrance, const GameObject* pTraveler, TeleportType teleport )
    {
        const SceneComponent* const pPlace = entrance.getPrimarySceneComponent();
        if ( pPlace == nullptr )
        {
            SW_LOG_ERROR_ID( "CarriedState.EntranceWithoutTransform", "입구 오브젝트 '%#' 에 자리(씬 컴포넌트)가 없어 플레이어를 세우지 못했습니다", entrance.getName().c_str() );
            return false;
        }
        const float3  position = pPlace->getWorldPosition();
        const float32 yaw      = OrientationUtil::computeYawFromWorld( pPlace->getWorldMatrix() );
        bool          bPlaced  = pTraveler == nullptr; // 모두를 세우는 이동은 폰이 없는 씬에서도 진 것이 아니다
        // shortcut: 플레이어 모두 같은 자리에 선다. 한 화면에 여럿이 걷는 게임이 월드 이동을 쓰면 입구에 벌릴 거리를 적는다.
        for ( const PlayerControllerComponent* const pPlayer : manager.getComponentRegistry().getAll<PlayerControllerComponent>() )
        {
            PawnComponent* const  pPawn = pPlayer != nullptr ? pPlayer->findPawn() : nullptr;
            SceneComponent* const pRoot = pPawn != nullptr ? pPawn->getOwner().getPrimarySceneComponent() : nullptr;
            if ( pRoot == nullptr )
                continue;
            const bool bTraveling = pTraveler == nullptr || pTraveler == &pPawn->getOwner() || pTraveler == &pPlayer->getOwner();
            if ( bTraveling == false )
                continue; // 다른 사람이 문을 밟았다
            bPlaced                                     = true;
            CharacterMovementComponent* const pMovement = pPawn->getOwner().getComponent<CharacterMovementComponent>();
            if ( teleport == TeleportType::TeleportPhysics )
            {
                // 두 방향의 차이만큼 이동기 · 강체의 속도와 시선 · 카메라를 함께 돌리는 것은 걸어서 넘는 링크와 같은 일이다.
                const float32 bodyYaw = pMovement != nullptr ? pMovement->getFacingYaw() : OrientationUtil::computeYawFromWorld( pRoot->getWorldMatrix() );
                manager.traverseLink( pPawn->getOwner(), SceneLinkTransform::make( pRoot->getWorldPosition(), quaternion::makeFromYawPitchRoll( bodyYaw, 0.0f, 0.0f ), position,
                                                                                   quaternion::makeFromYawPitchRoll( yaw, 0.0f, 0.0f ), false ) );
            }
            else
            {
                pRoot->teleportTo( position, teleport );
                if ( pMovement != nullptr )
                    pMovement->setFacingYaw( yaw );
                pPawn->requestControlRotation( yaw, pPawn->getIntent()._controlPitch );
            }
            for ( TeleportTriggerComponent* const pPortal : manager.getComponentRegistry().getAll<TeleportTriggerComponent>() )
            {
                if ( pPortal != nullptr )
                    pPortal->expectTransitionArrival( pPawn->getOwner().getHandle() );
            }
        }
        if ( bPlaced == false )
            SW_LOG_ERROR_ID( "CarriedState.TravelerNotPlayer", "월드를 옮긴 '%#' 은 폰을 쥔 플레이어가 아니라 입구 '%#' 에 세우지 못했습니다", pTraveler->getName().c_str(), entrance.getName().c_str() );
        return bPlaced;
    }
} // namespace sw
