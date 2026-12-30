#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchModeCatalog.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    XMLElementReadResult MatchModeCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        using Element                          = XMLCatalogElement<MatchModeCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&MatchModeCatalog::loadMode>( MatchModeCatalog::kModeElement ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool MatchModeCatalog::loadMode( const XMLNode& node, ValidationContext& context )
    {
        auto [mode, bRead] = XMLFields::readProperties<MatchModeDef>( node, context );
        if ( bRead == false )
            return false;
        const string ruleError = mode.describeRuleErrors(); // 적지 않은 필수 값(matchTimeLimit)도 범위 밖이라 여기서 걸린다
        if ( ruleError.empty() == false )
        {
            context.addError( "MatchModeCatalog.ModeBreaksRule", "모드 '%#': %#", mode._modeID, ruleError );
            return false;
        }
        if ( mode._roomRules.empty() == false )
        {
            const SharedAssetRef<ContentRuleCatalog> pRules = mode._roomRules.load();
            if ( pRules == nullptr )
            {
                context.addError( "MatchModeCatalog.RoomRulesUnreadable", "mode '%#' cannot read its room rules", mode._modeID.c_str() );
                return false;
            }
            mode._listRoomRuleDef = pRules->getAll();
        }
        return GameDataXML::addUnique( mode, context, _modeCatalog );
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<MatchModeCatalog>::load`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( MatchModeCatalog, MatchModeCatalog, SW_KIT_API, MatchModeCatalog::kAssetType.withLoader( AssetTypeLoader::of<MatchModeCatalog>( MemoryTag::Game ) ) );
} // namespace sw
