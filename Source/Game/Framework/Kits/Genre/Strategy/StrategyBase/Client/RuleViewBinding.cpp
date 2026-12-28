#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/StrategyBase/Client/RuleViewBinding.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"

namespace sw
{
    const RuleViewCatalog* RuleViewBinding::open( const AssetRef<RuleViewCatalog>& path, const utf8* pOwnerName )
    {
        _views.bind( path.load() );
        const RuleViewCatalog* const pViews = _views.findBound();
        if ( pViews == nullptr )
        {
            SW_LOG_ERROR_ID( "RuleViewBinding.CatalogMissing", "%#: 모델 표 '%#' 가 비었거나 읽지 못했다 - 아무것도 그리지 않는다", pOwnerName, path.c_str() );
            return nullptr;
        }
        requestModels( *pViews );
        return pViews;
    }

    void RuleViewBinding::requestModels( const RuleViewCatalog& views )
    {
        _models.clear();
        for ( const string& path : views.makeAllMeshPaths() )
        {
            _models.add( MeshCache::request( path, MeshCPUAccess::ReleaseAfterUpload ) );
        }
    }
} // namespace sw
