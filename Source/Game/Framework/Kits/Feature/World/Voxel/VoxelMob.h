/**
 * @file VoxelMob.h
 * @brief 어두운 땅에서 생겨 플레이어를 쫓는 밤의 몹입니다. 생성 시점 · 상한은 공용 `SpawnDirector`, 밝기는 `VoxelLight`, 걸음은 `VoxelBody` 를 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBody.h"
#include "Game/Framework/Runtime/Character/AI/SpawnDirector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class VoxelWorld;

    /** @brief 몹의 몸 · 전투 · 생성 규칙입니다. 값은 데이터(`VoxelGameModeComponent` 의 `_mobRules`)에 있습니다. */
    REFLECT()
    struct SW_KIT_API VoxelMobRules
    {
        REFLECT_BODY();
        PROPERTY( Required )
        VoxelBodySettings _body{};
        PROPERTY( Required, Min = 1 )
        int32 _health{ 0 };
        PROPERTY( Required, Min = 0 )
        int32 _damage{ 0 }; ///< 한 번 때릴 때 깎는 체력
        PROPERTY( Required, Min = 0.1, Units = s )
        Duration _attackInterval{};
        PROPERTY( Required, Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _attackRange{ 0.0f };
        PROPERTY( Required, Min = 0.0, Units = m )
        float32 _spawnMinDistance{ 0.0f };
        PROPERTY( Required, Min = 0.0, Units = m )
        float32 _spawnMaxDistance{ 0.0f };
        PROPERTY( Required, Min = 0, Max = 15 )
        int32 _spawnMaxLight{ 0 }; ///< 이 광량 이하인 칸에만 생긴다(마인크래프트의 밝기 조건)
    };

    /** @brief 살아 있는 몹 하나입니다. */
    REFLECT( DevReflect )
    struct VoxelMob
    {
        REFLECT_BODY( DevReflect );
        VoxelBody _body{};
        Countdown _attackWait{}; ///< 다음 공격까지
        uint32    _spawnID{ 0 };
        int32     _health{ 0 };
    };

    /**
     * @class VoxelMobManager
     * @brief 월드의 몹 목록입니다. 스폰 표는 빌리며 이 객체보다 오래 살아야 합니다.
     * @details shortcut: 몹 종류는 하나(표의 항목 이름과 상관없이 같은 규칙)이고 지표에만 생긴다(동굴 속은 비어 있다), 종류를 늘리거나 동굴 몹이 필요하면
     *          항목별 규칙과 기둥 안의 빈 칸 탐색을 더한다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API VoxelMobManager
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr StateFormatDesc kStateFormat{ "VXMB" };
        static constexpr int32           kMaxMobs = 32; ///< 저장본에서 받는 상한

        VoxelMobManager();

        /** @brief 몹을 모두 걷고 표 · 규칙 · 씨앗을 겁니다. */
        void initialize( const SpawnTable& table, const VoxelMobRules& rules, uint32 seed );

        /**
         * @brief 생성 · 추적 · 공격 · 낮의 소멸을 한 걸음 진행합니다.
         * @param target 플레이어의 발 위치입니다. @p bHostile 이 거짓(창작 모드)이면 쫓지도 때리지도 않습니다.
         * @param skyLevel 지금 하늘빛입니다. 낮(`VoxelLight::kMaxLevel`)에 하늘이 트인 몹은 사라집니다.
         */
        void update( const VoxelWorld& world, const float3& target, bool bHostile, uint8 skyLevel, float32 deltaTime );
        /** @brief 광선이 처음 맞는 몹의 번호입니다. 없으면 0 입니다. */
        [[nodiscard]] uint32 findHit( const float3& origin, const float3& direction, float32 reach, float32& outDistance ) const;
        /** @brief 몹 @p spawnID 를 때립니다. 체력이 다하면 걷습니다. 없는 번호면 false 입니다. */
        [[nodiscard]] bool hit( uint32 spawnID, int32 damage );
        /** @brief @p position 에 바로 세웁니다(광량 · 거리 조건 없음). */
        void add( uint32 spawnID, const float3& position );
        /** @brief 선 몹을 모두 걷습니다(월드의 블록이 통째로 바뀔 때). 준 피해의 합 · 생성 간격 · 난수는 그대로 잇습니다 — 합을 지우면 플레이어가 줄어든 만큼 회복한다. */
        void removeAll();

        int32                   getCount() const { return static_cast<int32>( _listMob.size() ); }
        const vector<VoxelMob>& getMobs() const { return _listMob; }
        const VoxelMobRules&    getRules() const { return _rules; }
        /** @brief 지금까지 몹이 플레이어에게 준 피해의 합입니다. 플레이어는 늘어난 만큼 체력을 깎습니다. */
        int32 getDealtDamage() const { return _dealtDamage; }

        SW_DECLARE_STATE_IO();

    private:
        /** @brief 생성 자리를 골라 세웁니다. 조건에 맞는 자리를 못 찾으면 false 입니다. */
        [[nodiscard]] bool trySpawn( const VoxelWorld& world, const float3& target, uint8 skyLevel, uint32 spawnID );
        void               removeAt( size_t index );

    private:
        vector<VoxelMob>      _listMob;
        SpawnDirector         _director;
        DeterministicRandom32 _random;
        int32                 _dealtDamage;
        VoxelMobRules         _rules;
        const SpawnTable*     _pTable;
    };
} // namespace sw
