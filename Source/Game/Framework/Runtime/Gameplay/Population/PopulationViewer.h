/**
 * @file PopulationViewer.h
 * @brief 인구를 두르는 플레이어와, 그 눈앞에서 생기거나 사라지지 않게 자리를 고르는 규칙입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    class PopulationCatalog;
    struct DeterministicRandom32;
    struct PopulationCatalogRootParams;

    /** @brief 플레이어 한 사람입니다. 원격 플레이어의 폰도 듭니다. 자리 규칙은 난수를 받은 것만 쓰고 결과가 등록 순서에 매이지 않습니다. */
    struct SW_GAME_API PopulationViewer
    {
        float3        _position{};
        float3        _forward{ 0.0f, 0.0f, 1.0f }; ///< 조종자가 보는 수평 방향
        uint64        _objectID{ 0 };
        hashed_string _zone{}; ///< 밀도 줄이 있는 구역의 이름(없으면 비어 있다)

        /** @brief 플레이어 폰을 오브젝트 id 순서로 모읍니다. */
        static vector<PopulationViewer> collect( const GameObjectManager& manager, const PopulationCatalog& catalog );
        /** @brief 가장 가까운 플레이어까지의 수평 거리입니다. 플레이어가 없으면 float32 최댓값입니다. */
        static float32 computeNearestDistance( const vector<PopulationViewer>& listViewer, const float3& point );
        /** @brief 누군가가 바닥 자리 @p point 를 보고 있으면 true 입니다. @p targetObjectID 의 몸은 시야를 막지 않습니다(빈 자리는 0). */
        static bool isSeen( const GameObjectManager& manager, const PopulationCatalogRootParams& params, const vector<PopulationViewer>& listViewer, const float3& point, uint64 targetObjectID );
        /** @brief 새로 세워도 되는 자리면 true 입니다. 모든 플레이어에게서 `spawnInner` 밖이고 보이지 않는 자리다. */
        static bool canSpawnAt( const GameObjectManager& manager, const PopulationCatalogRootParams& params, const vector<PopulationViewer>& listViewer, const float3& point );

        /** @brief @p member 가 이 사람 둘레(`recycleDistance`)의 수에 들면 true 입니다. 장면 루트가 없으면 false 입니다. */
        bool isAround( const PopulationCatalogRootParams& params, const GameObject& member ) const;
        /** @brief 둘레 고리에서 보행자를 세울 내비메시 위 자리를 찾습니다. 몇 번 던져 못 찾으면 비어 있습니다. */
        optional<float3> findWalkPoint( const GameObjectManager& manager, const PopulationCatalogRootParams& params, const vector<PopulationViewer>& listViewer, DeterministicRandom32& random ) const;
    };
} // namespace sw
