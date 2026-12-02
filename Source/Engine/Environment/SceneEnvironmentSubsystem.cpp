#include "pch.h"

#include "Engine/Environment/SceneEnvironmentSubsystem.h"

#include "Core/Log/LogOnce.h"

#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Environment/EnvironmentUtil.h"
#include "Engine/Environment/Fog/FogComponent.h"
#include "Engine/Environment/Rain/RainOcclusionComponent.h"
#include "Engine/Environment/Sky/SkyComponent.h"
#include "Engine/Foundation/DeterministicRunSubsystem.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/Material/MaterialParameterCollection.h"
#include "Engine/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"

namespace sw
{
    // 키에 싣지 않는다: 하늘 · 안개 · 표면 변형 그리기 상태다.
    SW_SCENE_SUBSYSTEM( SceneEnvironmentSubsystem, FlushEnd, SceneFrameAccess::make( SceneDataKindSet{}, SceneDataKindSet{}, SceneDataKindSet{ SceneDataKind::Structure, SceneDataKind::Transform } ), SubsystemSimulationState::presentation() )

    SceneEnvironmentSubsystem::SceneEnvironmentSubsystem( GameObjectManager& manager )
        : _manager{ manager }
        , _surfaceDeform{}
        , _environment{}
        , _globalParameters{}
        , _bHasSurfaceDeform{ SW_FALSE }
        , _bGlobalParametersRequested{ SW_FALSE }
    {
    }

    bool SceneEnvironmentSubsystem::isEnvironmentTimeFrozen()
    {
        return engine::isEveryEngineSubsystemBound() && engine::getSubsystem<DeterministicRunSubsystem>().getPolicy()._bFreezeEnvironmentTime == SW_TRUE;
    }

    void SceneEnvironmentSubsystem::update( float32 deltaTime )
    {
        if ( isEnvironmentTimeFrozen() == false ) // 결정적 사진은 바람 시간을 0 에 멈춘다
            _environment._w += deltaTime;
        float3 viewPosition{};
        if ( EnvironmentUtil::findViewPosition( _manager, viewPosition ) )
            _environment = float4{ viewPosition._x, viewPosition._y, viewPosition._z, _environment._w };
    }

    void SceneEnvironmentSubsystem::onSceneCleared()
    {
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

    bool SceneEnvironmentSubsystem::findSky( SkyGradient& outGradient ) const
    {
        return SkyComponent::findSky( _manager, outGradient );
    }

    bool SceneEnvironmentSubsystem::findFog( const float3& viewPosition, FogSettings& outSettings ) const
    {
        return FogComponent::findFog( _manager, viewPosition, outSettings );
    }

    bool SceneEnvironmentSubsystem::findRainOcclusion( RainOcclusionSettings& outSettings ) const
    {
        return RainOcclusionComponent::findRainOcclusion( _manager, outSettings );
    }

    bool SceneEnvironmentSubsystem::findSurfaceDeform( SurfaceDeformBinding& outBinding ) const
    {
        outBinding = _surfaceDeform;
        return _bHasSurfaceDeform == SW_TRUE;
    }

    MaterialGlobals SceneEnvironmentSubsystem::collectMaterialGlobals()
    {
        if ( _bGlobalParametersRequested == SW_FALSE && engine::isEveryEngineSubsystemBound() )
        {
            _bGlobalParametersRequested = SW_TRUE;
            _globalParameters           = MaterialParameterCollection::acquire( AssetID{ engine::getSubsystem<EngineDefaultAssets>()._materialGlobals.get() } ); // 읽지 못하면 받기가 오류를 남긴다
        }
        MaterialGlobals globals;
        globals._environment = _environment;
        if ( _globalParameters != nullptr && _globalParameters->writeGlobals( globals ) == false )
            SW_LOG_ERROR_ONCE_ID( "SceneEnvironmentSubsystem.MaterialGlobalMissing", "The material globals collection (EngineDefaultAssets _materialGlobals) does not feed every MaterialGlobalSlot - the missing globals stay zero" );
        return globals;
    }
} // namespace sw
