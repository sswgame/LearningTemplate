#include "pch.h"

#include "Game/Framework/Runtime/Foundation/Presentation/RuleViewCatalog.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Foundation/GameData/XMLCatalogReadResult.h"

namespace sw
{
    vector<string> RuleViewCatalog::makeAllMeshPaths() const
    {
        vector<string> listPath;
        for ( const RuleViewDef& view : getAll() )
        {
            VectorUtil::addUnique( listPath, view._mesh.path() );
        }
        return listPath;
    }

    uint32 RuleViewCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<RuleViewCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&RuleViewCatalog::loadView>( "View" ),
        };
        const XMLCatalogReadResult result = XMLCatalogReadResult::readInDocumentOrder( *this, root, context, kArrElement );
        return result._loadedCount;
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
        (void)add( view ); // 같은 id 는 카탈로그가 알리고 뒤의 것을 버린다
        return true;
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<RuleViewCatalog>::acquire`). */
    SW_MODULE_SHARED_ASSET_CACHE( RuleViews, RuleViewCatalog, SW_GAME_API, RuleViewCatalog::kAssetType.withLoader( AssetTypeLoader::of<RuleViewCatalog>( MemoryTag::Game ) ) );
} // namespace sw
