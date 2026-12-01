#include "pch.h"

#include "GameFramework/Runtime/Gameplay/Appearance/MaterialTintCache.h"

#include "Engine/Graphics/Material/MaterialInstance.h"
#include "Engine/Visual/Component/MeshComponent.h"

namespace sw
{
    MaterialTintCache::MaterialTintCache()
        : _listEntry{}
    {
    }

    shared_ptr<MaterialInstance> MaterialTintCache::acquire( Material* pMaterial, const SRGBColor& color )
    {
        if ( pMaterial == nullptr )
            return nullptr;
        for ( const Entry& entry : _listEntry )
        {
            if ( entry._color == color && entry._instance->getParent() == pMaterial )
                return entry._instance;
        }
        Entry entry;
        entry._instance = MaterialInstance::create( pMaterial );
        if ( entry._instance == nullptr )
            return nullptr;
        entry._instance->setVectorParameter( hashed_string( kMaterialColorParameter ), color.toEncoded() ); // 패킹이 sRGB 를 선형으로 푼다
        entry._color = color;
        _listEntry.push_back( entry );
        return entry._instance;
    }

    bool MaterialTintCache::apply( MeshComponent& mesh, const SRGBColor& color )
    {
        shared_ptr<MaterialInstance> instance = acquire( mesh.getMaterial(), color );
        if ( instance == nullptr )
            return false;
        mesh.setMaterialInstance( std::move( instance ) );
        return true;
    }
} // namespace sw
