#include "pch.h"

#include "GameFramework/Kits/Feature/Online/Leaderboard/Server/LeaderboardCatalog.h"

#include "Core/String/StringUtil.h"

#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "GameFramework/Runtime/Foundation/GameData/GameDataXML.h"
#include "GameFramework/Runtime/Foundation/GameData/XMLCatalogReadResult.h"

namespace sw
{
    namespace
    {
        /**
         * @brief @p node 를 스키마 @p TDef 로 읽고, 원장 자산 id 속성 @p pAssetAttribute 를 `LedgerAssetID` 칸 @p pAssetID 에 넣습니다.
         * @details 자산 칸은 리플렉션 칸이 아니라 손으로 읽는다. 규칙 밖 글은 오류이고, 빠진 속성은 @p bRequired 일 때만 오류다(아니면 빈 id 로 둔다).
         */
        template <typename TDef>
        bool readDefWithAsset( const XMLNode& node, const utf8* pAssetAttribute, bool bRequired, LedgerAssetID TDef::* pAssetID, ValidationContext& context, TDef& outDef )
        {
            auto [def, bRead]       = XMLFields::readProperties<TDef>( node, context, { string_view( pAssetAttribute ) } );
            outDef                  = std::move( def );
            const utf8* const pText = node.findAttribute( pAssetAttribute );
            if ( pText == nullptr )
            {
                if ( bRequired == false )
                    return bRead;
                context.addError( "LeaderboardCatalog.AssetMissing", "<%# %#=...> needs a ledger asset id ([0-9a-z_.-], lowercase)", node.getName(), pAssetAttribute );
                return false;
            }
            const optional<LedgerAssetID> assetID = LedgerAssetID::tryParse( pText );
            if ( assetID.has_value() == false )
            {
                context.addError( "LeaderboardCatalog.AssetInvalid", "<%# %#=\"%#\"> needs a ledger asset id ([0-9a-z_.-], lowercase)", node.getName(), pAssetAttribute, pText );
                return false;
            }
            outDef.*pAssetID = *assetID;
            return bRead;
        }
    } // namespace
} // namespace sw

namespace sw
{
    uint32 LeaderboardCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 정의의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값 · 모르는 열거 이름은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        using Element                          = XMLCatalogElement<LeaderboardCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&LeaderboardCatalog::loadBoard>( "Board" ),
            Element::of<&LeaderboardCatalog::loadAchievement>( "Achievement" ),
        };
        return XMLCatalogReadResult::readInDocumentOrder( *this, root, context, kArrElement )._loadedCount;
    }

    bool LeaderboardCatalog::loadBoard( const XMLNode& node, ValidationContext& context )
    {
        LeaderboardDef board;
        if ( readBoard( node, context, board ) == false )
            return false;
        _listBoard.push_back( std::move( board ) );
        return true;
    }

    bool LeaderboardCatalog::loadAchievement( const XMLNode& node, ValidationContext& context )
    {
        OnlineAchievementDef achievement;
        if ( readDefWithAsset( node, "rewardAsset", false, &OnlineAchievementDef::_rewardAssetID, context, achievement ) == false )
            return false;
        _listAchievement.push_back( std::move( achievement ) );
        return true;
    }

    bool LeaderboardCatalog::readBoard( const XMLNode& node, ValidationContext& context, LeaderboardDef& outBoard )
    {
        auto [board, bValid] = XMLFields::readProperties<LeaderboardDef>( node, context );
        outBoard             = std::move( board );
        for ( XMLNode seasonNode = node.findChild( "Season" ); seasonNode; seasonNode = seasonNode.findNextSibling( "Season" ) )
        {
            auto [season, bSeasonRead] = XMLFields::readProperties<LeaderboardSeason>( seasonNode, context );
            bValid                     = bSeasonRead && bValid;
            bValid                     = GameDataXML::readChildrenInto( seasonNode, "Reward", season._listRewardTier, [&context]( const XMLNode& child, LeaderboardRewardTier& outTier )
                                { return readDefWithAsset( child, "asset", true, &LeaderboardRewardTier::_assetID, context, outTier ); } ) &&
                     bValid;
            outBoard._listSeason.push_back( std::move( season ) );
        }
        return bValid;
    }
} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<LeaderboardCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( LeaderboardCatalog, LeaderboardCatalog, SW_KIT_SERVER_API, LeaderboardCatalog::kAssetType.withLoader( AssetTypeLoader::of<LeaderboardCatalog>( MemoryTag::Game ) ) );
} // namespace sw
