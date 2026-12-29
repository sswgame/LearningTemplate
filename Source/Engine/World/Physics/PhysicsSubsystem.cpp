#include "pch.h"

#include "Engine/World/Physics/PhysicsSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    PhysicsSubsystem::PhysicsSubsystem()
        : _settings{}
        , _groundQueryLayerMask{ PhysicsLayerMask::makeEmpty() } // 설정이 없으면 물리 씬도 없다
        , _listTraceLayerMask{}
        , _bInitialized{ SW_FALSE }
    {
    }

    PhysicsSubsystem::~PhysicsSubsystem()
    {
        shutdown();
    }

    SubsystemInitResult PhysicsSubsystem::initializeSubsystem()
    {
        return initialize( AssetID{ engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._physicsSettings.get() } ) ? SubsystemInitResult::Succeeded : SubsystemInitResult::Failed;
    }

    span<const utf8* const> PhysicsSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { TaskSubsystem::kSubsystemName, AssetManager::kSubsystemName, EngineDefaultAssetsSubsystem::kSubsystemName };
        return kArrDependency;
    }

    span<const utf8* const> PhysicsSubsystem::getSubsystemDependents() const
    {
        static constexpr const utf8* kArrDependent[] = { SceneSubsystem::kSubsystemName };
        return kArrDependent;
    }

    bool PhysicsSubsystem::initialize( const AssetID& assetID )
    {
        const string_view settingsPath = assetID.view();
        if ( _bInitialized )
            return true;

        // 설정 표는 엔진 필수 데이터다. 없거나 틀리면 코드 기본 표로 대신하지 않고 기동이 실패한다.
        PhysicsSettings settings;
        if ( settings.loadFromAsset( assetID ) == false )
        {
            SW_LOG_ERROR_ID( "PhysicsSubsystem.PhysicsSettingsCouldNot", "Physics settings '%#' could not be loaded", settingsPath );
            return false;
        }
        applySettings( settings );

        if ( PhysicsBackend::initialize3D() == false )
            return false;
        PhysicsBackend::initialize2D();
        _bInitialized = SW_TRUE;
        SW_LOG_INFO_ID( "PhysicsSubsystem.PhysicsReadyLayersMaterials", "Physics ready: %# collision channels, %# materials, %# sub-steps per fixed step", _settings._listChannel.size(), _settings._listMaterial.size(), _settings._subStepCount );
        return true;
    }

    void PhysicsSubsystem::shutdown()
    {
        if ( _bInitialized == false )
            return;
        PhysicsBackend::shutdown3D();
        _bInitialized = SW_FALSE;
    }

    unique_ptr<IPhysicsScene3D> PhysicsSubsystem::createScene3D() const
    {
        return createScene3DWith( _settings );
    }

    unique_ptr<IPhysicsScene3D> PhysicsSubsystem::createScene3DWith( const PhysicsSettings& settings ) const
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag }; // 씬 물리가 처음 물을 때(게임 코드의 조회) 늦게 만든다 — 부른 쪽의 태그가 아니다
        if ( canCreateScene( settings, "createScene3D" ) == false )
            return nullptr;
        return PhysicsBackend::createScene3D( settings );
    }

    bool PhysicsSubsystem::canCreateScene( const PhysicsSettings& settings, const utf8* pCaller ) const
    {
        if ( _bInitialized == false )
        {
            SW_LOG_ERROR_ID( "PhysicsSubsystem.CreateScenePhysicsSystemNot", "%#: the physics system is not initialized", pCaller );
            return false;
        }
        string label{ pCaller };
        label += " settings";
        return ValidationContext::validateAndReport( settings, label );
    }

    unique_ptr<IPhysicsScene2D> PhysicsSubsystem::createScene2D() const
    {
        return createScene2DWith( _settings );
    }

    unique_ptr<IPhysicsScene2D> PhysicsSubsystem::createScene2DWith( const PhysicsSettings& settings ) const
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag }; // 씬 물리가 처음 물을 때(게임 코드의 조회) 늦게 만든다 — 부른 쪽의 태그가 아니다
        if ( canCreateScene( settings, "createScene2D" ) == false )
            return nullptr;
        return PhysicsBackend::createScene2D( settings );
    }

    float3 PhysicsSubsystem::getConfiguredGravity()
    {
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
            return engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().getSettings()._gravity;
        return PhysicsSettings{}._gravity;
    }

    optional<PhysicsLayerMask> PhysicsSubsystem::findTraceLayerMask( const hashed_string& traceChannel ) const
    {
        if ( const TraceLayerMask* pMask = VectorUtil::findBy<&TraceLayerMask::_channel>( _listTraceLayerMask, traceChannel ) )
            return pMask->_layers;
        return _settings.makeTraceLayerMask( traceChannel ); // 트레이스 채널이 아니다 — 오류는 이 함수가 남긴다
    }

    void PhysicsSubsystem::applySettings( const PhysicsSettings& settings )
    {
        _settings             = settings;
        _groundQueryLayerMask = _settings.makeGroundQueryLayerMask();
        _listTraceLayerMask.clear();
        for ( const CollisionChannelDef& channel : _settings._listChannel )
        {
            if ( channel._type != CollisionChannelType::Trace )
                continue;
            if ( const optional<PhysicsLayerMask> layers = _settings.makeTraceLayerMask( channel._name ) )
                _listTraceLayerMask.push_back( TraceLayerMask{ channel._name, *layers } );
        }
    }

    float32 PhysicsSubsystem::getConfiguredGravityMagnitude()
    {
        return getConfiguredGravity().getLength();
    }

    bool PhysicsSubsystem::setSettings( const PhysicsSettings& settings )
    {
        if ( ValidationContext::validateAndReport( settings, "setSettings" ) == false )
            return false;
        applySettings( settings );
        return true;
    }

    SW_ENGINE_SUBSYSTEM_SLOT( PhysicsSubsystem );
    SW_ENGINE_SUBSYSTEM( PhysicsSubsystem, Startup, engine::kDefaultSubsystemFactory );
} // namespace sw
