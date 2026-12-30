/**
 * @file HordeSpawnerComponent.h
 * @brief 밤마다 생존자가 보지 못하는 자리에서 감염체 무리를 세워 거점으로 보냅니다(7 Days to Die 의 습격, 레프트 4 데드의 AI 디렉터 스폰 자리).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/PrefabAssetType.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Character/AI/Director/AIDirector.h"
#include "Game/Framework/Runtime/Character/AI/Director/AIDirectorProfile.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class HordeSpawnerComponent
     * @brief 오브젝트 둘레 `_spawnRadius` 고리 위에 `_prefab` 을 `_interval` 마다 `_batch` 마리씩, 한 물결에 `_count` 마리까지 세웁니다.
     * @details 물결의 감염체가 모두 쓰러지면 `_restDuration` 뒤 `_waveGrowth` 마리 많은 다음 물결이 오고, `_waveCount` 물결을 버티면 끝입니다(콜 오브 듀티 좀비의 라운드).
     *          생존자의 `_downNeed` 수치가 0 이 되면 진 것이고, 감염체를 치우고 생존자를 되살려 첫 물결부터 다시 합니다. 세운 감염체의 목표는 이 오브젝트(거점)다. 생존자(`NeedsComponent` 를 가진 사람)가 바라보고 시선이 닿는 자리는 건너뜁니다.
     *          낮이 되면 센 수를 지워 다음 밤에 다시 옵니다. 판 상태 시계(`GameStateComponent`)가 없는 씬은 `_bNightOnly` 면 오지 않습니다.
     */
    REFLECT( Category = "Survival", DisplayName = "Horde Spawner", Tooltip = "Spawns a horde out of the survivors' view at night and sends it to this object" )
    class SW_GAME_API HordeSpawnerComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( HordeSpawnerComponent );

        explicit HordeSpawnerComponent( GameObject& owner );
        ~HordeSpawnerComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 감독의 지금 단계 이름입니다. 프로필이 없으면 빕니다. */
        FUNCTION( Watch = "Horde.Phase", Tooltip = "Pacing phase of the horde spawner on target" )
        string describePhase() const { return string( _director.getPhase().c_str() ); }
        /** @brief 상태 바이트에 감독(단계 · 긴장도)을 싣습니다. 프로필을 먼저 묶고 읽습니다. */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );

        int32 getWave() const { return _wave; }
        bool  isCleared() const { return _bCleared == SW_TRUE; }

    private:
        /** @brief 밤이 아니면 센 수를 지우고, 밤이면 간격마다 한 묶음을 세우고 물결을 넘깁니다(게임 스레드, 틱 밖). */
        FUNCTION( TestCallable )
        void update( GameObjectManager& manager );
        /** @brief `_downNeed` 가 0 이 된 생존자가 있으면 판을 처음으로 되돌리고 true 를 반환합니다. */
        bool restartIfDown( GameObjectManager& manager );
        /** @brief `_pacing` 을 받아 감독을 엽니다(한 번). */
        void bindPacing();
        /** @brief 거점 둘레에서 깨어 있는 감염체 수를 긴장도 신호 `enemiesNear` 로 넣고 감독을 `_frameTime` 만큼 흘립니다. 프로필이 없으면 아무것도 하지 않습니다. */
        FUNCTION( TestCallable )
        void advancePacing( const GameObjectManager& manager );
        /** @brief 이번 간격에 세울 수입니다. 프로필이 있으면 `_batch` 에 지금 단계의 스폰 배율을 곱해 올림합니다(쉬는 단계는 0). */
        FUNCTION( TestCallable )
        int32 computeBatch() const;
        /** @brief 고리에서 @p index 번째 후보부터 찾은, 어느 생존자도 보지 못하는 자리입니다. 모두 보이면 없습니다. */
        FUNCTION( TestCallable )
        optional<float3> findSpawnPoint( const GameObjectManager& manager, int32 index ) const;

    private:
        PROPERTY( Category = "Horde", DisplayName = "Pacing", Tooltip = "Optional AI director profile; its phases scale the batch by tension" )
        AssetRef<AIDirectorProfile> _pacing;
        PROPERTY( NoSave )
        shared_ptr<const AIDirectorProfile> _pProfile;
        PROPERTY( CustomSave )
        AIDirector _director{};
        PROPERTY( Category = "Horde", DisplayName = "Prefab", Tooltip = "Threat prefab to spawn" )
        AssetRef<PrefabAsset> _prefab;
        PROPERTY( Category = "Wave", DisplayName = "Wave Count", Min = 1, Tooltip = "Waves to survive per night" )
        int32 _waveCount{ 1 };
        PROPERTY( Category = "Wave", DisplayName = "Wave Growth", Min = 0, Tooltip = "Extra threats each later wave" )
        int32 _waveGrowth{ 0 };
        PROPERTY( Category = "Wave", DisplayName = "Rest", Min = 0.0, Units = s, Tooltip = "Quiet time before the next wave" )
        Duration _restDuration{ Duration::fromSeconds( 5 ) };
        PROPERTY( Category = "Wave", DisplayName = "Down Need", Tooltip = "The run is lost when a survivor's need of this name runs out; empty never loses" )
        hashed_string _downNeed{};
        PROPERTY( Category = "Wave", DisplayName = "Recover Action", Tooltip = "Needs action applied to a downed survivor when the run restarts" )
        hashed_string _recoverAction{};
        PROPERTY( Category = "Horde", DisplayName = "Batch", Min = 1 )
        int32 _batch{ 5 };
        PROPERTY( Category = "Horde", DisplayName = "Count", Min = 0, Tooltip = "Spawned in the first wave" )
        int32 _count{ 20 };
        PROPERTY( Category = "Horde", DisplayName = "Interval", Min = 0.0, Units = s )
        Duration _interval{ Duration::fromSeconds( 2 ) };
        PROPERTY( Category = "Horde", DisplayName = "Spawn Radius", Min = 0.0, Units = m )
        float32 _spawnRadius{ 20.0f };
        PROPERTY( Category = "Horde", DisplayName = "View Half Angle", Min = 0.0, Max = 180.0 )
        Radians _viewHalfAngle{ Radians::fromDegrees( 70.0f ) };
        PROPERTY( Category = "Horde", DisplayName = "Night Only", Min = 0, Max = 1 )
        uint8 _bNightOnly{ SW_TRUE };

        PROPERTY( RuntimeState, Min = 0, Max = 1, Watch = "Horde.Cleared", Tooltip = "1 after the last wave is put down" )
        uint8 _bCleared{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _spawnedCount{ 0 };
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _waitLeft{ 0.0f };
        PROPERTY( RuntimeState, Min = 1, Watch = "Horde.Wave", Tooltip = "Current wave, from 1" )
        int32 _wave{ 1 };
        PROPERTY( RuntimeState, Min = 0, Watch = "Horde.Losses", Tooltip = "Runs lost because a survivor went down" )
        int32 _lossCount{ 0 };
        PROPERTY( NoSave )
        float32 _frameTime{ 0.0f };
        PROPERTY( NoSave )
        vector<Component*> _listNearScratch{};
        PROPERTY( NoSave )
        vector<AIDirectorEvent> _listEventScratch{};
    };
} // namespace sw
