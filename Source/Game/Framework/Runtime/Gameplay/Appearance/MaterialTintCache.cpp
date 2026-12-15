#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/MaterialTintCache.h"

#include "Engine/Graphics/Material/MaterialInstance.h"
#include "Engine/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/Visual/Component/MeshComponent.h"

namespace sw
{
    MaterialTintCache::MaterialTintCache()
        : _listEntry{}
    {
    }

    shared_ptr<MaterialInstance> MaterialTintCache::acquireLinear( Material* pMaterial, const float4& linearColor )
    {
        if ( pMaterial == nullptr )
            return nullptr;
        for ( const Entry& entry : _listEntry )
        {
            const float4& cached     = entry._linearColor;
            const bool    bSameColor = cached._x == linearColor._x && cached._y == linearColor._y && cached._z == linearColor._z && cached._w == linearColor._w;
            if ( bSameColor && entry._instance->getParent() == pMaterial )
                return entry._instance;
        }
        Entry entry;
        entry._instance = MaterialInstance::create( pMaterial );
        if ( entry._instance == nullptr )
            return nullptr;
        entry._instance->setLinearColorParameter( MaterialStandardPropertyInfo::makeName( MaterialStandardProperty::Color ), linearColor );
        entry._linearColor = linearColor;
        _listEntry.push_back( entry );
        return entry._instance;
    }

    bool MaterialTintCache::applyLinear( MeshComponent& mesh, const float4& linearColor )
    {
        shared_ptr<MaterialInstance> instance = acquireLinear( mesh.getMaterial(), linearColor );
        if ( instance == nullptr )
            return false;
        mesh.setMaterialInstance( std::move( instance ) );
        return true;
    }
} // namespace sw
