#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/StrategyBase/Client/RuleViewCatalog.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    vector<string> RuleViewCatalog::makeAllMeshPaths() const
    {
        vector<string> paths;
        paths.reserve( getAll().size() );
        for ( const RuleViewDef& view : getAll() )
        {
            paths.push_back( view._mesh.path() );
        }
        VectorUtil::sortUnique( paths ); // 호출자는 미리 읽을 메시를 모을 뿐이라 순서가 필요 없다
        return paths;
    }

    XMLElementReadResult RuleViewCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                        = XMLCatalogElement<RuleViewCatalog>;
        static constexpr Element kElements[] = {
            Element::of<&RuleViewCatalog::loadView>( "View" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kElements );
    }

    bool RuleViewCatalog::loadView( const XMLNode& node, ValidationContext& context )
    {
        // 세 칸은 리플렉션 필수 칸이다 — 빠진 칸 · 빈 이름(XMLFields.RequiredFieldMissing) · 범위 밖 폭(XMLFields.ValueOutOfRange)을 이름과 함께 알린다.
        auto [view, bViewRead] = XMLFields::readProperties<RuleViewDef>( node, context );
        if ( bViewRead == false )
        {
            context.addError( "RuleViewCatalog.ViewInvalidFieldsSkipped", "view '%#' has invalid fields - skipped", view._id.view() );
            return false;
        }
        return GameDataXML::addUnique( view, context, *this );
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<RuleViewCatalog>::load`). */
    SW_MODULE_SHARED_ASSET_CACHE( RuleViews, RuleViewCatalog, SW_KIT_BASE_CLIENT_API, RuleViewCatalog::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<RuleViewCatalog>( MemoryTag::Game ) ) );
} // namespace sw
