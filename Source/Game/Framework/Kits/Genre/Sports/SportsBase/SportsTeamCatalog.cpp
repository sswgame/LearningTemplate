#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/SportsTeamCatalog.h"

#include "Core/Base/expected.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    SportsTeamCatalog::SportsTeamCatalog() = default;

    XMLElementReadResult SportsTeamCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<SportsTeamCatalog>;
        static constexpr Element kArrElement[] = { Element::of<&SportsTeamCatalog::loadTeam>( "Team" ) };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool SportsTeamCatalog::loadTeam( const XMLNode& node, ValidationContext& context )
    {
        auto [team, bValid] = XMLFields::readProperties<SportsTeamDef>( node, context );
        return bValid && GameDataXML::addUnique( team, context, *this );
    }

    bool SportsTeamCatalog::validateTeam( const SportsTeamDef& team, int32 playerCount, vector_reference<const utf8* const> listStatName, ValidationContext& context )
    {
        if ( static_cast<int32>( team._listPlayer.size() ) < playerCount )
        {
            context.addError( "SportsTeamCatalog.TooFewPlayers", "<Team id=\"%#\"> 의 선수가 %# 명이라 %# 명을 내보내지 못합니다", team._id.c_str(), team._listPlayer.size(), playerCount );
            return false;
        }
        bool bValid = true;
        for ( int32 index = 0; index < playerCount; ++index )
        {
            const SportsPlayerDef& player = team._listPlayer[index];
            bValid                        = player._stats.validateNames( listStatName, player._name.c_str(), context ) && bValid;
            for ( const utf8* const pStatName : listStatName )
            {
                const optional<float32> value  = player._stats.findValue( hashed_string( pStatName ) );
                const bool              bInUse = value.has_value() && 0.0f <= *value && *value <= 1.0f;
                if ( bInUse )
                    continue;
                context.addError( "SportsTeamCatalog.StatUnusable", "<Player name=\"%#\"> 의 능력치 '%#' 가 없거나 0 .. 1 밖입니다", player._name.c_str(), pStatName );
                bValid = false;
            }
        }
        return bValid;
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<SportsTeamCatalog>::load`). */
    SW_MODULE_SHARED_ASSET_CACHE( SportsTeamCatalog, SportsTeamCatalog, SW_KIT_BASE_API, SportsTeamCatalog::kAssetType.withLoader( AssetTypeLoader::of<SportsTeamCatalog>( MemoryTag::Game ) ) );
} // namespace sw
