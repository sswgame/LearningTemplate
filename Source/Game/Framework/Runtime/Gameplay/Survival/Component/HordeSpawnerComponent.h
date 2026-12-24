/**
 * @file HordeSpawnerComponent.h
 * @brief 밤마다 생존자가 보지 못하는 자리에서 감염체 무리를 세워 거점으로 보냅니다(7 Days to Die 의 습격, 레프트 4 데드의 AI 디렉터 스폰 자리).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Prefab/PrefabAssetKind.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class HordeSpawnerComponent
     * @brief 오브젝트 둘레 `_spawnRadius` 고리 위에 `_prefab` 을 `_interval` 마다 `_batch` 마리씩, 한 밤에 `_count` 마리까지 세웁니다.
     * @details 세운 감염체의 목표는 이 오브젝트(거점)다. 생존자(`NeedsComponent` 를 가진 사람)가 바라보고 시선이 닿는 자리는 건너뜁니다.
     *          낮이 되면 센 수를 지워 다음 밤에 다시 옵니다. 판 상태 시계(`GameStateComponent`)가 없는 씬은 `_bNightOnly` 면 오지 않습니다.
     */
    REFLECT( Category = "Survival", DisplayName = "Horde Spawner", Tooltip = "Spawns a horde out of the survivors' view at night and sends it to this object" )
    class SW_GAME_API HordeSpawnerComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit HordeSpawnerComponent( GameObject& owner );
        ~HordeSpawnerComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 고리에서 @p index 번째 후보부터 찾은, 어느 생존자도 보지 못하는 자리입니다. 모두 보이면 없습니다. */
        optional<float3> findSpawnPoint( const GameObjectManager& manager, int32 index ) const;
        int32            getSpawnedCount() const { return _spawnedCount; }

    private:
        /** @brief 밤이 아니면 센 수를 지우고, 밤이면 간격마다 한 묶음을 세웁니다(게임 스레드, 틱 밖). */
        void update( GameObjectManager& manager );

    private:
        PROPERTY( Category = "Horde", DisplayName = "Prefab", Tooltip = "Threat prefab to spawn" )
        AssetRef<PrefabAsset> _prefab;
        PROPERTY( Category = "Horde", DisplayName = "Count", Min = 0, Tooltip = "Spawned per night" )
        int32 _count{ 20 };
        PROPERTY( Category = "Horde", DisplayName = "Batch", Min = 1 )
        int32 _batch{ 5 };
        PROPERTY( Category = "Horde", DisplayName = "Interval", Min = 0.0, Units = s )
        Duration _interval{ Duration::fromSeconds( 2 ) };
        PROPERTY( Category = "Horde", DisplayName = "Spawn Radius", Min = 0.0, Units = m )
        float32 _spawnRadius{ 20.0f };
        PROPERTY( Category = "Horde", DisplayName = "View Half Angle", Min = 0.0, Max = 180.0 )
        Radians _viewHalfAngle{ Radians::fromDegrees( 70.0f ) };
        PROPERTY( Category = "Horde", DisplayName = "Night Only", Min = 0, Max = 1 )
        uint8 _bNightOnly{ SW_TRUE };

        PROPERTY( RuntimeState, Min = 0 )
        int32 _spawnedCount{ 0 };
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _waitLeft{ 0.0f };
        PROPERTY( Transient )
        float32 _frameTime{ 0.0f };
    };
} // namespace sw
