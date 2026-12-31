#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/Component/SportsGameModeComponent.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    SportsGameModeComponent::SportsGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pTeams{}
    {
    }

    SportsGameModeComponent::~SportsGameModeComponent() = default;

    const SportsTeamDef& SportsGameModeComponent::getTeam( int32 side ) const
    {
        // `bindTeams` 가 두 id 를 확인한 판만 열린다. 다시 읽힌 표에서 팀이 빠지면 디렉터의 상태 읽기가 새 표를 거절한다.
        return *_pTeams->find( side == SportsSide::kHome ? _homeTeam : _awayTeam );
    }

    bool SportsGameModeComponent::bindTeams( int32 playerCount, vector_reference<const utf8* const> listStatName )
    {
        if ( followBoundCatalog( _pTeams ) == false )
            return false;
        ValidationContext context{ "SportsTeamCatalog" };
        for ( const hashed_string& teamID : { _homeTeam, _awayTeam } )
        {
            const SportsTeamDef* const pTeam = _pTeams->find( teamID );
            if ( pTeam == nullptr )
                context.addError( "SportsTeamCatalog.UnknownTeam", "팀 '%#' 이 팀 표에 없습니다", teamID.c_str() );
            else
                (void)SportsTeamCatalog::validateTeam( *pTeam, playerCount, listStatName, context ); // 틀린 것은 문맥에 남고 아래 report 가 판정한다
        }
        return context.report();
    }
} // namespace sw
