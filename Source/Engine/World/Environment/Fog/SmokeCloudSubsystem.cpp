#include "pch.h"

#include "Engine/World/Environment/Fog/SmokeCloudSubsystem.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/World/Environment/SceneEnvironmentSubsystem.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Physics/Field/WindComponent.h"
#include "Engine/World/Physics/Smoke/SmokeHoleQueueSubsystem.h"

namespace sw
{
    SW_SCENE_SUBSYSTEM( SmokeCloudSubsystem, FlushEnd, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{ SceneDataType::Structure, SceneDataType::Transform } ) )

    SmokeCloudSubsystem::SmokeCloudSubsystem( GameObjectManager& manager )
        : _manager{ manager }
        , _listTaken{}
    {
    }

    void SmokeCloudSubsystem::update( GameSeconds deltaTime )
    {
        _manager.getSubsystem<SmokeHoleQueueSubsystem>().take( _listTaken );
        const auto view = _manager.getComponentRegistry().getAll<SmokeCloudComponent>();
        if ( view.empty() )
            return;

        float3       wind{};
        WindSettings settings{};
        // 결정적 사진은 바람을 멈춘다(환경 시간과 같은 규칙).
        if ( SceneEnvironmentSubsystem::isEnvironmentTimeFrozen() == false && WindComponent::tryGetWind( _manager, settings ) )
            wind = settings.computeVelocity( float3{}, 0.0f );
        for ( SmokeCloudComponent* pCloud : view )
        {
            if ( pCloud == nullptr || pCloud->isActiveInHierarchy() == false )
                continue;
            pCloud->advance( deltaTime.count(), wind );
            for ( const SmokeHole& hole : _listTaken )
            {
                pCloud->addHole( hole );
            }
        }
    }
} // namespace sw
