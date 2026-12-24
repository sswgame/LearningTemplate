#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Server/LeaderboardCatalog.h"

#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    namespace
    {
        /** @brief 자산 글을 읽는 둘째 스키마가 넘기는 이름입니다. 모르는 속성은 첫 스키마 읽기가 이미 알린다. */
        bool acceptAnyName( const utf8* )
        {
            return true;
        }

        /**
         * @brief @p node 를 스키마 @p TDef 로 읽고, 원장 자산 id 글(@p TAssetParams 의 칸 @p pAssetText)을 `LedgerAssetID` 칸 @p pAssetID 에 넣습니다.
         * @details 규칙 밖 글은 오류이고, 빠지거나 빈 속성은 @p bRequired 일 때만 오류다(아니면 빈 id 로 둔다).
         */
        template <typename TDef, typename TAssetParams>
        PropertyReadResult<TDef> readDefWithAsset( const XMLNode& node, string TAssetParams::* pAssetText, bool bRequired, LedgerAssetID TDef::* pAssetID, ValidationContext& context )
        {
            PropertyReadResult<TDef> read   = XMLFields::readProperties<TDef>( node, context, &XMLFields::isFieldName<TAssetParams> );
            const auto               params = XMLFields::readProperties<TAssetParams>( node, context, &acceptAnyName );
            const string&            text   = params._value.*pAssetText;
            const string             name   = XMLFields::getFieldAttributeName( params._value, text );
            if ( text.empty() )
            {
                if ( bRequired == false )
                    return read;
                context.addError( "LeaderboardCatalog.AssetMissing", "<%# %#=...> needs a ledger asset id ([0-9a-z_.-], lowercase)", node.getName(), name.c_str() );
                read._bValid = false;
                return read;
            }
            const optional<LedgerAssetID> assetID = LedgerAssetID::tryParse( text );
            if ( assetID.has_value() == false )
            {
                context.addError( "LeaderboardCatalog.AssetInvalid", "<%# %#=\"%#\"> needs a ledger asset id ([0-9a-z_.-], lowercase)", node.getName(), name.c_str(), text.c_str() );
                read._bValid = false;
                return read;
            }
            read._value.*pAssetID = *assetID;
            return read;
        }
    } // namespace
} // namespace sw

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
        auto [board, bRead] = readBoard( node, context );
        if ( bRead == false )
            return false;
        _listBoard.push_back( std::move( board ) );
        return true;
    }

    bool LeaderboardCatalog::loadAchievement( const XMLNode& node, ValidationContext& context )
    {
        auto [achievement, bRead] = readDefWithAsset( node, &LeaderboardAchievementAsset::_rewardAsset, false, &OnlineAchievementDef::_rewardAssetID, context );
        if ( bRead == false )
            return false;
        _listAchievement.push_back( std::move( achievement ) );
        return true;
    }

    PropertyReadResult<LeaderboardDef> LeaderboardCatalog::readBoard( const XMLNode& node, ValidationContext& context )
    {
        PropertyReadResult<LeaderboardDef> read = XMLFields::readProperties<LeaderboardDef>( node, context );
        for ( const XMLNode seasonNode : node.children( "Season" ) )
        {
            auto [season, bSeasonRead] = XMLFields::readProperties<LeaderboardSeason>( seasonNode, context );
            read._bValid               = bSeasonRead && read._bValid;
            read._bValid               = GameDataXML::readChildrenInto( seasonNode, "Reward", season._listRewardTier, [&context]( const XMLNode& child )
                          { return readDefWithAsset( child, &LedgerAssetAttribute::_asset, true, &LeaderboardRewardTier::_assetID, context ); } ) &&
                           read._bValid;
            read._value._listSeason.push_back( std::move( season ) );
        }
        return read;
    }
} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<LeaderboardCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( LeaderboardCatalog, LeaderboardCatalog, SW_KIT_SERVER_API, LeaderboardCatalog::kAssetType.withLoader( AssetTypeLoader::of<LeaderboardCatalog>( MemoryTag::Game ) ) );
} // namespace sw
