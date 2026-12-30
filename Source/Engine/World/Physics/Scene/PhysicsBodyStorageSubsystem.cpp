/**
 * @file PhysicsBodyStorageSubsystem.cpp
 * @brief 강체 칸 저장소 서비스의 수명과 등록입니다.
 */
#include "pch.h"

#include "Engine/World/Physics/Scene/PhysicsBodyStorageSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/World/Physics/Component/CharacterController2DComponent.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/WheeledVehicleComponent.h"

namespace sw
{
    PhysicsBodyStorageSubsystem::PhysicsBodyStorageSubsystem()
        : _pool3D{}
        , _pool2D{}
        , _commandPools{}
    {
        std::apply( []( auto&... pPool )
        { ( ( pPool = make_unique<typename std::decay_t<decltype( pPool )>::element_type>() ), ... ); }, _commandPools );
    }

    PhysicsBodyStorageSubsystem::~PhysicsBodyStorageSubsystem()
    {
        // 서비스 범위가 내려갈 때 칸이 남았으면 그 강체 · 컨트롤러 · 차가 새었다(`SceneTransformStorageSubsystem` 와 같은 경고). 페이지는 그래도 놓는다.
        const uint32 commandSlotCount = std::apply( []( const auto&... pPool )
        { return ( pPool->getLiveSlotCount() + ... ); }, _commandPools );
        const uint32 liveSlotCount    = _pool3D.getLiveSlotCount() + _pool2D.getLiveSlotCount() + commandSlotCount;
        if ( liveSlotCount != 0 )
        {
            SW_LOG_WARNING_ID( "PhysicsBodyStorageSubsystem.LiveSlotsAtShutdown", "Physics body store still has %# live slots at shutdown - a rigid body, character controller or vehicle component leaked",
                               liveSlotCount );
        }
    }

    // 강체 칸 저장소 — 트랜스폼 칸 저장소와 같은 서비스 범위라 엔진 범위의 어느 컴포넌트보다 나중에 내려간다.
    SW_ENGINE_SUBSYSTEM( PhysicsBodyStorageSubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
