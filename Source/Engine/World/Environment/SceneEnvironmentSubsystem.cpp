#include "pch.h"

#include "Engine/World/Environment/SceneEnvironmentSubsystem.h"

#include "Core/Log/LogOnce.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Rendering/Graphics/Material/MaterialParameterCollection.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/World/Environment/Fog/FogComponent.h"
#include "Engine/World/Environment/Foliage/FoliageInfluencerComponent.h"
#include "Engine/World/Environment/Rain/RainOcclusionComponent.h"
#include "Engine/World/Environment/Sky/SkyComponent.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/SceneViewSet.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Physics/Field/WindComponent.h"

namespace sw
{
    SW_SCENE_SUBSYSTEM( SceneEnvironmentSubsystem, FlushEnd, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{ SceneDataType::Structure, SceneDataType::Transform } ) )

    SceneEnvironmentSubsystem::SceneEnvironmentSubsystem( GameObjectManager& manager )
        : _manager{ manager }
        , _identity{ IdentityToken::make() }
        , _surfaceDeform{}
        , _environment{}
        , _globalParameters{}
        , _bHasSurfaceDeform{ SW_FALSE }
        , _bGlobalParametersRequested{ SW_FALSE }
    {
    }

    bool SceneEnvironmentSubsystem::isEnvironmentTimeFrozen()
    {
        return DeterministicRunUtil::getRunPolicy().shouldFreezeEnvironmentTime();
    }

    void SceneEnvironmentSubsystem::update( GameSeconds deltaTime )
    {
        if ( isEnvironmentTimeFrozen() == false ) // 결정적 사진은 바람 시간을 0 에 멈춘다
            _environment._w += deltaTime.count();
        float3 viewPosition{};
        float3 viewForward{};
        if ( _manager.getViews().tryGetPose( viewPosition, viewForward ) )
        {
            _environment = float4{ viewPosition._x, viewPosition._y, viewPosition._z, _environment._w };
            WaterBodyComponent::followView( _manager, viewPosition ); // 끝없는 바다의 LOD 격자가 시점 밑으로 따라온다
        }
    }

    void SceneEnvironmentSubsystem::onSceneCleared()
    {
        _identity = IdentityToken::make();
        clearSurfaceDeform();
        _environment = float4{};
        _globalParameters.reset();
        _bGlobalParametersRequested = SW_FALSE;
    }

    void SceneEnvironmentSubsystem::setSurfaceDeform( const SurfaceDeformBinding& binding )
    {
        _surfaceDeform     = binding;
        _bHasSurfaceDeform = SW_TRUE;
    }

    void SceneEnvironmentSubsystem::clearSurfaceDeform()
    {
        _surfaceDeform     = SurfaceDeformBinding{};
        _bHasSurfaceDeform = SW_FALSE;
    }

    bool SceneEnvironmentSubsystem::tryGetSky( SkyGradient& outGradient ) const
    {
        return SkyComponent::tryGetSky( _manager, outGradient );
    }

    bool SceneEnvironmentSubsystem::tryGetFog( const float3& viewPosition, FogSettings& outSettings ) const
    {
        return FogComponent::tryGetFog( _manager, viewPosition, outSettings );
    }

    bool SceneEnvironmentSubsystem::tryGetRainOcclusion( RainOcclusionSettings& outSettings ) const
    {
        return RainOcclusionComponent::tryGetRainOcclusion( _manager, outSettings );
    }

    bool SceneEnvironmentSubsystem::tryGetSurfaceDeform( SurfaceDeformBinding& outBinding ) const
    {
        outBinding = _surfaceDeform;
        return _bHasSurfaceDeform == SW_TRUE;
    }

    MaterialGlobals SceneEnvironmentSubsystem::collectMaterialGlobals()
    {
        if ( _bGlobalParametersRequested == SW_FALSE && engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
        {
            _bGlobalParametersRequested = SW_TRUE;
            _globalParameters           = MaterialParameterCollection::load( AssetID{ engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._materialGlobals.get() } ); // 읽지 못하면 받기가 오류를 남긴다
        }
        MaterialGlobals globals;
        globals._arrValue[MaterialGlobal::Environment] = _environment;
        WindSettings wind;
        if ( WindComponent::tryGetWind( _manager, wind ) )
            globals._arrValue[MaterialGlobal::Wind] = float4{ wind._direction._x, wind._direction._y, wind._speed, wind._strength };
        FoliageInfluencerComponent::collectNearest( _manager, float3{ _environment._x, _environment._y, _environment._z }, globals );
        if ( _globalParameters != nullptr && _globalParameters->writeGlobals( globals ) == false )
            SW_LOG_ERROR_ONCE_ID( "SceneEnvironmentSubsystem.MaterialGlobalMissing", "The material globals collection (EngineDefaultAssets _materialGlobals) does not feed every MaterialGlobalSlot - the missing globals stay zero" );
        return globals;
    }
} // namespace sw
