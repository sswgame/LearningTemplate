#include "pch.h"

#include "Engine/Rendering/Graphics/Material/MaterialRenderVersion.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"

namespace sw
{
    void MaterialRenderVersion::bump( const void* pOwner )
    {
        ++_value;
        MaterialCache* const pCache = AssetManager::findAssetCache<MaterialCache>( engine::EngineScopeUtil::findSubsystem<AssetManager>() );
        if ( pCache != nullptr )
            pCache->getRenderValueLog().record( pOwner ); // 엔진 없이 만든 머티리얼은 읽는 쪽(`capture`)도 "모름" 이라 적을 곳이 없다
    }

    MaterialRenderInputs MaterialRenderInputs::capture()
    {
        MaterialRenderInputs inputs{};
        inputs._shaderReflectionGeneration = engine::EngineScopeUtil::getSubsystem<ShaderCacheSubsystem>().getReflectionManifests().getGeneration();
        MaterialCache* const pCache        = AssetManager::findAssetCache<MaterialCache>( engine::EngineScopeUtil::findSubsystem<AssetManager>() );
        if ( pCache == nullptr )
            return inputs; // 머티리얼 · 텍스처 캐시를 볼 수 없다 — 모르는 값이다(건너뛰지 않는다)
        inputs._materialRevision = pCache->getRenderValueLog().getGeneration();
        inputs._bKnown           = SW_TRUE;
        return inputs;
    }
} // namespace sw
