#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/MaterialTintCache.h"

#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"

namespace sw
{
    MaterialTintCache::MaterialTintCache()
        : _entries{}
    {
    }

    const shared_ptr<MaterialInstance>* MaterialTintCache::getOrCreate( Material* pMaterial, const float4& linearColor )
    {
        if ( pMaterial == nullptr )
            return nullptr;
        for ( const Entry& entry : _entries )
        {
            const float4& cached     = entry._linearColor;
            const bool    bSameColor = cached._x == linearColor._x && cached._y == linearColor._y && cached._z == linearColor._z && cached._w == linearColor._w;
            if ( bSameColor && entry._instance->getParent() == pMaterial )
                return &entry._instance;
        }
        Entry entry;
        entry._instance = MaterialInstance::create( pMaterial );
        if ( entry._instance == nullptr )
            return nullptr;
        entry._instance->setLinearColorParameter( MaterialStandardPropertyInfo::makeName( MaterialStandardProperty::Color ), linearColor );
        entry._linearColor = linearColor;
        _entries.push_back( std::move( entry ) );
        return &_entries.back()._instance;
    }

    shared_ptr<MaterialInstance> MaterialTintCache::getOrCreateLinearInstance( Material* pMaterial, const float4& linearColor )
    {
        const shared_ptr<MaterialInstance>* pInstance = getOrCreate( pMaterial, linearColor );
        return pInstance != nullptr ? *pInstance : nullptr;
    }

    bool MaterialTintCache::applyLinear( MeshComponent& mesh, const float4& linearColor )
    {
        const shared_ptr<MaterialInstance>* pInstance = getOrCreate( mesh.getMaterial(), linearColor );
        if ( pInstance == nullptr )
            return false;
        // 프레임마다 부르는 길이라 이미 건 인스턴스면 참조 횟수(원자 증감)를 건드리지 않는다.
        if ( mesh.getRawMaterialInstance() != pInstance->get() )
            mesh.setMaterialInstance( *pInstance );
        return true;
    }
} // namespace sw
