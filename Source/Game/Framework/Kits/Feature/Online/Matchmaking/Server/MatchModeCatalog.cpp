#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchModeCatalog.h"

#include "Core/String/StringUtil.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    XMLElementReadResult MatchModeCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        using Element                          = XMLCatalogElement<MatchModeCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&MatchModeCatalog::loadMode>( "Mode" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool MatchModeCatalog::loadMode( const XMLNode& node, ValidationContext& context )
    {
        // 정의의 id 필드(`_modeID`)은 와이어 · 저장 이름이라 데이터의 `id` 속성은 손으로 읽는다.
        auto [mode, bValid] = XMLFields::readProperties<MatchModeDef>( node, context );
        const utf8* pID     = node.findAttribute( "id" );
        if ( StringUtil::isNullOrEmpty( pID ) )
        {
            context.addError( "MatchModeCatalog.ModeNeedsId", "<Mode> needs id=\"...\"" );
            return false;
        }
        mode._modeID = pID;
        if ( bValid && mode._roomRules.empty() == false )
        {
            const SharedAssetRef<ContentRuleCatalog> pRules = mode._roomRules.acquire();
            if ( pRules == nullptr )
            {
                context.addError( "MatchModeCatalog.RoomRulesUnreadable", "mode '%#' cannot read its room rules", pID );
                return false;
            }
            mode._listRoomRule = pRules->getAll();
        }
        if ( bValid )
            _listMode.push_back( std::move( mode ) );
        return bValid;
    }
} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<MatchModeCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( MatchModeCatalog, MatchModeCatalog, SW_KIT_SERVER_API, MatchModeCatalog::kAssetType.withLoader( AssetTypeLoader::of<MatchModeCatalog>( MemoryTag::Game ) ) );
} // namespace sw
