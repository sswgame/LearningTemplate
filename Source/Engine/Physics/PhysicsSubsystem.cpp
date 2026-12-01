#include "pch.h"

#include "Engine/Physics/PhysicsSubsystem.h"

#include "Core/Memory/Memory.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Content/Pack/AssetCookRoot.h"
#include "Engine/Foundation/EngineSubsystemRegistration.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Physics/IPhysicsScene.h"
#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Scene/SceneSubsystem.h"

namespace sw
{
    PhysicsSubsystem::PhysicsSubsystem()
        : _settings{}
        , _bInitialized{ SW_FALSE }
    {
    }

    PhysicsSubsystem::~PhysicsSubsystem()
    {
        shutdown();
    }

    span<const utf8* const> PhysicsSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { TaskSubsystem::kSubsystemName, AssetManager::kSubsystemName };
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
        _settings = settings;

        if ( PhysicsBackend::initialize3D() == false )
            return false;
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
        return createScene3D( _settings );
    }

    unique_ptr<IPhysicsScene3D> PhysicsSubsystem::createScene3D( const PhysicsSettings& settings ) const
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag }; // 씬 물리가 처음 물을 때(게임 코드의 조회) 늦게 만든다 — 부른 쪽의 태그가 아니다
        if ( _bInitialized == false )
        {
            SW_LOG_ERROR_ID( "PhysicsSubsystem.CreateScene3DPhysicsSystemNot", "createScene3D: the physics system is not initialized" );
            return nullptr;
        }
        if ( ValidationContext::validateAndReport( settings, "createScene3D settings" ) == false )
            return nullptr;
        return PhysicsBackend::createScene3D( settings );
    }

    unique_ptr<IPhysicsScene2D> PhysicsSubsystem::createScene2D() const
    {
        return createScene2D( _settings );
    }

    unique_ptr<IPhysicsScene2D> PhysicsSubsystem::createScene2D( const PhysicsSettings& settings ) const
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag }; // 씬 물리가 처음 물을 때(게임 코드의 조회) 늦게 만든다 — 부른 쪽의 태그가 아니다
        if ( _bInitialized == false )
        {
            SW_LOG_ERROR_ID( "PhysicsSubsystem.CreateScene2DPhysicsSystemNot", "createScene2D: the physics system is not initialized" );
            return nullptr;
        }
        if ( ValidationContext::validateAndReport( settings, "createScene2D settings" ) == false )
            return nullptr;
        return PhysicsBackend::createScene2D( settings );
    }

    float3 PhysicsSubsystem::getConfiguredGravity()
    {
        if ( engine::isEveryEngineSubsystemBound() )
            return engine::getSubsystem<PhysicsSubsystem>().getSettings()._gravity;
        return PhysicsSettings{}._gravity;
    }

    uint32 PhysicsSubsystem::getGroundQueryLayerMask()
    {
        if ( engine::isEveryEngineSubsystemBound() )
            return engine::getSubsystem<PhysicsSubsystem>().getSettings().makeGroundQueryLayerMask();
        return MathUtil::kMaxUInt32;
    }

    float32 PhysicsSubsystem::getConfiguredGravityMagnitude()
    {
        return getConfiguredGravity().getLength();
    }

    bool PhysicsSubsystem::setSettings( const PhysicsSettings& settings )
    {
        if ( ValidationContext::validateAndReport( settings, "setSettings" ) == false )
            return false;
        _settings = settings;
        return true;
    }
} // namespace sw

namespace sw
{
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( PhysicsSubsystem, GameVisible, Process, Startup, (), SW_ENGINE_DEFAULT_FACTORY( PhysicsSubsystem ) );
} // namespace sw

// 물리 설정은 상수로 읽는다(이름 검증은 서비스 없이도) - 쓰는 것만 담는 팩 쿠킹의 뿌리다(`AssetCookRoot.h`).
SW_ASSET_COOK_ROOT( PhysicsSettings, ::sw::PhysicsSubsystem::kSettingsPath );
