#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardCatalog.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    XMLElementReadResult LeaderboardCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 정의의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값 · 모르는 열거 이름은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        using Element                          = XMLCatalogElement<LeaderboardCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&LeaderboardCatalog::loadBoard>( "Board" ),
            Element::of<&LeaderboardCatalog::loadAchievement>( "Achievement" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool LeaderboardCatalog::loadBoard( const XMLNode& node, ValidationContext& context )
    {
        const auto [board, bRead] = readBoard( node, context );
        if ( bRead == false )
            return false;
        const string ruleError = board.describeRuleErrors();
        if ( ruleError.empty() == false )
        {
            context.addError( "LeaderboardCatalog.BoardBreaksRule", "보드 '%#': %#", board._boardID, ruleError );
            return false;
        }
        return GameDataXML::addUnique( board, context, _boardCatalog );
    }

    bool LeaderboardCatalog::loadAchievement( const XMLNode& node, ValidationContext& context )
    {
        const auto [achievement, bRead] = XMLFields::readProperties<OnlineAchievementDef>( node, context );
        if ( bRead == false )
            return false;
        const string ruleError = achievement.describeRuleErrors();
        if ( ruleError.empty() == false )
        {
            context.addError( "LeaderboardCatalog.AchievementBreaksRule", "업적 '%#': %#", achievement._achievementID, ruleError );
            return false;
        }
        return GameDataXML::addUnique( achievement, context, _achievementCatalog );
    }

    PropertyReadResult<LeaderboardDef> LeaderboardCatalog::readBoard( const XMLNode& node, ValidationContext& context )
    {
        PropertyReadResult<LeaderboardDef> read = XMLFields::readProperties<LeaderboardDef>( node, context );
        for ( const XMLNode seasonNode : node.children( "Season" ) )
        {
            auto [season, bSeasonRead] = XMLFields::readProperties<LeaderboardSeason>( seasonNode, context );
            read._bValid               = bSeasonRead && read._bValid;
            read._bValid               = GameDataXML::readChildrenInto( seasonNode, "Reward", context, season._listRewardTier ) && read._bValid;
            read._value._listSeason.push_back( std::move( season ) );
        }
        return read;
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<LeaderboardCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( LeaderboardCatalog, LeaderboardCatalog, SW_KIT_API, LeaderboardCatalog::kAssetType.withLoader( AssetTypeLoader::of<LeaderboardCatalog>( MemoryTag::Game ) ) );
} // namespace sw
