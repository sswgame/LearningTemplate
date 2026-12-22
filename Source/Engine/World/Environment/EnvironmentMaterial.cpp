#include "pch.h"

#include "Engine/World/Environment/EnvironmentMaterial.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"

namespace sw
{
    EnvironmentMaterial::EnvironmentMaterial()
        : _materialLease{}
        , _instance{}
    {
    }

    EnvironmentMaterial::~EnvironmentMaterial()
    {
        release();
    }

    bool EnvironmentMaterial::acquire( string_view path )
    {
        release();
        if ( path.empty() || engine::isEveryEngineSubsystemBound() == false )
            return false;
        _materialLease = engine::getSubsystem<AssetManager>().getAssetCache<MaterialCache>().acquireForDraw( path );
        if ( _materialLease.get() == nullptr )
            return false;
        _instance = MaterialInstance::create( _materialLease.get() );
        return true;
    }

    void EnvironmentMaterial::release()
    {
        // 인스턴스를 먼저 해제한다. 머티리얼을 해제하는 순간 캐시가 지울 수 있다.
        _instance.reset();
        _materialLease.reset();
    }

    void EnvironmentMaterial::setVector( const hashed_string& name, const float4& value )
    {
        if ( _instance != nullptr )
            _instance->setVectorParameter( name, value );
    }

    void EnvironmentMaterial::setTexture( const hashed_string& name, string_view texturePath )
    {
        if ( _instance != nullptr && texturePath.empty() == false )
            _instance->setTextureParameter( name, texturePath );
    }
} // namespace sw
