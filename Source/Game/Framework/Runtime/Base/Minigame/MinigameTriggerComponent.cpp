#include "pch.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameTriggerComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Runtime/Base/Minigame/IMinigameMatchmaking.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    MinigameTriggerComponent::MinigameTriggerComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Local ) // 매치형은 닿은 클라이언트가 줄을 서고, 나머지는 서버(와 혼자 하는 게임)만 판정한다 — `canEnterHere` 가 가른다
    {
    }

    bool MinigameTriggerComponent::canEnterHere( const MinigameSubsystem& flow, const GameObject& activator ) const
    {
        const SceneNetContext* const pLink = SceneNetContextSubsystem::findBoundFor( *this );
        if ( pLink == nullptr )
            return true; // 혼자 하는 게임
        const bool bServer = pLink->_role == NetPeerRole::Server;
        if ( flow.isMatchMinigame( _minigame.view() ) == false )
            return bServer;
        const IMinigameMatchmaking* const pMatchmaking = GameInstanceSubsystem::findSubsystem<IMinigameMatchmaking>();
        return bServer == false && pMatchmaking != nullptr && pMatchmaking->isLocalPlayer( activator );
    }

    bool MinigameTriggerComponent::onVolumeActivated( const GameObject& activator )
    {
        MinigameSubsystem* const pFlow = GameInstanceSubsystem::findSubsystem<MinigameSubsystem>();
        if ( _minigame.empty() || pFlow == nullptr )
        {
            SW_LOG_ERROR_ID( "MinigameTrigger.NothingToEnter", "Minigame trigger '%#' %# - nothing is entered", getOwnerName().c_str(),
                             _minigame.empty() ? "has no minigame name" : "is in a world without a running game" );
            return false;
        }
        if ( canEnterHere( *pFlow, activator ) == false )
            return false;
        // 하위 레벨 미니게임은 이 볼륨의 변환에 얹는다(언리얼 레벨 인스턴스 액터 자리) — 씬 전환 미니게임은 자리를 보지 않는다.
        const GameObject&           owner     = getOwner();
        optional<SubLevelPlacement> placement = nullopt;
        placement                             = MinigameSubsystem::makeAnchorPlacement( owner );
        if ( placement.has_value() )
            placement->_position = placement->_position + _subLevelOffset;
        pFlow->requestEnter( _minigame.view(), placement ); // 틱 뒤 작업이다 — 스냅숏 · 씬 요청은 다음 게임 프레임 앞에서 한다
        return true;
    }
} // namespace sw
