/**
 * @file PopulationViewer.h
 * @brief 인구를 두르는 플레이어와, 그 눈앞에서 생기거나 사라지지 않게 자리를 고르는 규칙입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Radians.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    class PopulationCatalog;
    struct DeterministicRandom32;
    struct PopulationCatalogRootParams;

    /** @brief 플레이어가 볼 수 있다고 치는 범위입니다. 값은 쓰는 카탈로그의 루트가 갖습니다. */
    struct PopulationSight
    {
        Radians _halfAngle{};         ///< 시선에서 이 안이면 보인다
        float32 _maxDistance{ 0.0f }; ///< 이보다 멀면 보이지 않는 것으로 친다(m)
        float32 _eyeHeight{ 0.0f };   ///< 시야선을 긋는 높이(m)
    };

    /** @brief 플레이어 한 사람입니다. 원격 플레이어의 폰도 듭니다. 자리 규칙은 난수를 받은 것만 쓰고 결과가 등록 순서에 매이지 않습니다. */
    struct SW_GAME_API PopulationViewer
    {
        float3        _position{};
        float3        _forward{ 0.0f, 0.0f, 1.0f }; ///< 조종자가 보는 수평 방향
        uint64        _objectID{ 0 };
        hashed_string _zone{}; ///< 밀도 줄이 있는 구역의 이름(`findZone`. 없으면 비어 있다)

        /** @brief 플레이어 폰을 오브젝트 id 순서로 모읍니다. 구역은 비워 둡니다. 리스폰 · 폰 교체 사이에는 비어 있을 수 있습니다. */
        static vector<PopulationViewer> collect( const GameObjectManager& manager );
        /** @brief 가장 가까운 플레이어까지의 수평 거리입니다. 플레이어가 없으면 비어 있습니다. */
        static optional<float32> computeNearestDistance( const vector<PopulationViewer>& listViewer, const float3& point );
        /** @brief 누군가가 바닥 자리 @p point 를 보고 있으면 true 입니다. @p targetObjectID 의 몸은 시야를 막지 않습니다(빈 자리는 0). */
        static bool isSeen( const GameObjectManager& manager, const PopulationSight& sight, const vector<PopulationViewer>& listViewer, const float3& point, uint64 targetObjectID );
        /** @brief 새로 세워도 되는 자리면 true 입니다. 모든 플레이어에게서 `spawnInner` 밖이고 보이지 않는 자리다. */
        static bool canSpawnAt( const GameObjectManager& manager, const PopulationCatalogRootParams& params, const vector<PopulationViewer>& listViewer, const float3& point );

        /** @brief 이 사람이 든 구역 가운데 @p catalog 에 밀도 줄이 있는 것의 이름입니다. 겹치면 오브젝트 id 가 작은 쪽이고, 없으면 비어 있습니다. */
        hashed_string findZone( const GameObjectManager& manager, const PopulationCatalog& catalog ) const;
        /** @brief @p member 가 이 사람 둘레(`recycleDistance`)의 수에 들면 true 입니다. 장면 루트가 없으면 false 입니다. */
        bool isAround( const PopulationCatalogRootParams& params, const GameObject& member ) const;
        /** @brief 둘레 고리에서 보행자를 세울 내비메시 위 자리를 찾습니다. 몇 번 던져 못 찾으면 비어 있습니다. */
        optional<float3> findWalkPoint( const GameObjectManager& manager, const PopulationCatalogRootParams& params, const vector<PopulationViewer>& listViewer, DeterministicRandom32& random ) const;
    };
} // namespace sw
