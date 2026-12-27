#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/BombMission/BombMissionGameModeComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/Match/BombMission/BombSiteComponent.h"

namespace sw
{
    namespace
    {
        struct BombMissionGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "BMGM" };
        };
    } // namespace

    BombMissionGameModeComponent::BombMissionGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
    {
    }

    bool BombMissionGameModeComponent::startGame()
    {
        if ( getOwner().getComponent<BombSiteComponent>() != nullptr )
            return true;
        SW_LOG_ERROR_ID( "BombMission.NeedsSite", "Bomb mission '%#' has no BombSiteComponent on the same object", getOwnerName().c_str() );
        return false;
    }

    void BombMissionGameModeComponent::updateMatch( GameSeconds /*frameTime*/ )
    {
        const BombSiteComponent* const pSite = getOwner().getComponent<BombSiteComponent>();
        if ( pSite == nullptr )
            return;
        const MatchResult result = toTeamResult( pSite->getMatchWinner(), _playerTeam );
        if ( result != MatchResult::Ongoing )
            finishMatch( result );
    }

    void BombMissionGameModeComponent::serializeGameState( StateIO& io )
    {
        // 디렉터가 따로 쥔 판 상태는 없다(라운드 상태는 지점의 칸이다).
        io.header( BombMissionGameModeComponentInternal::kStateFormat );
        if ( io.isOk() )
            io.end();
    }
} // namespace sw
