/**
 * @file PhysicsPoseStorageSubsystem.cpp
 * @brief 강체 칸 저장소 서비스의 수명과 등록입니다.
 */
#include "pch.h"

#include "Engine/World/Physics/Scene/PhysicsPoseStorageSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    PhysicsPoseStorageSubsystem::PhysicsPoseStorageSubsystem()
        : _pool3D{}
        , _pool2D{}
        , _commandPool3D{}
        , _commandPool2D{}
        , _vehicleInputPool{}
    {
    }

    PhysicsPoseStorageSubsystem::~PhysicsPoseStorageSubsystem()
    {
        // 서비스 범위가 내려갈 때 칸이 남았으면 그 강체 · 컨트롤러 · 차가 새었다(`SceneTransformStorageSubsystem` 와 같은 경고). 페이지는 그래도 놓는다.
        const uint32 liveSlotCount = _pool3D.getLiveSlotCount() + _pool2D.getLiveSlotCount() + _commandPool3D.getLiveSlotCount() + _commandPool2D.getLiveSlotCount() + _vehicleInputPool.getLiveSlotCount();
        if ( liveSlotCount != 0 )
        {
            SW_LOG_WARNING_ID( "PhysicsPoseStorageSubsystem.LiveSlotsAtShutdown", "Physics pose store still has %# live slots at shutdown - a rigid body, character controller or vehicle component leaked",
                               liveSlotCount );
        }
    }

    template <typename TCommand>
    PhysicsCommandSlot<TCommand>::PhysicsCommandSlot( PhysicsComponent* pOwner )
        : _pPage{ nullptr }
        , _slot{ engine::EngineScopeUtil::getSubsystem<PhysicsPoseStorageSubsystem>().getCommandPool<TCommand>().allocateSlot( pOwner, _pPage ) } // 할당이 앞에 선언한 `_pPage` 도 채운다
    {
    }

    template <typename TCommand>
    PhysicsCommandSlot<TCommand>::~PhysicsCommandSlot()
    {
        engine::EngineScopeUtil::getSubsystem<PhysicsPoseStorageSubsystem>().getCommandPool<TCommand>().freeSlot( _slot );
    }

    // 입력 종류는 `getCommandPool` 이 받는 셋뿐이다.
    template class SW_API PhysicsCommandSlot<CharacterCommand3D>;
    template class SW_API PhysicsCommandSlot<CharacterCommand2D>;
    template class SW_API PhysicsCommandSlot<VehicleDriverInput>;

    // 강체 칸 저장소 — 트랜스폼 칸 저장소와 같은 서비스 범위라 엔진 범위의 어느 컴포넌트보다 나중에 내려간다.
    SW_ENGINE_SUBSYSTEM_SLOT( PhysicsPoseStorageSubsystem );
    SW_ENGINE_SUBSYSTEM( PhysicsPoseStorageSubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
