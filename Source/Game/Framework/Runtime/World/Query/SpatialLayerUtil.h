/**
 * @file SpatialLayerUtil.h
 * @brief 같은 종류끼리 가까운 것을 찾는 컴포넌트(감염체 · 병사 · 통행 차)가 씬 공간 색인(`SceneSpatialGridSubsystem`)의 층 하나를 쓰는 도우미입니다.
 * @details 컴포넌트마다 항목 핸들 하나를 들고, 등록 · 로드 뒤에 `syncEntry`, 해제에 `removeEntry` 를 부른다. 읽는 쪽은 `collectNear` 로 후보를 고르고 지금 자리로 판정한다.
 *          후보의 차례는 올린 순서라 등록 순서로 전체를 도는 것과 같다. 순서에 기대는 계산(누적 밀기 · 같은 거리 가르기)의 결과가 그대로다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSpatialGridSubsystem.h"

namespace sw
{
    class Component;

    /** @struct SpatialLayerUtil @brief 파일 머리말 참고. */
    struct SW_GAME_API SpatialLayerUtil
    {
        /** @brief 층마다 처음 거는 셀 크기(m)입니다. 반 크기가 큰 항목이 오르면 색인이 셀을 키운다. */
        static constexpr float32 kCellSize = 8.0f;
        /**
         * @brief 색인이 본 자리와 지금 자리의 차이로 두는 여유(m)입니다. 색인은 지난 `SpatialIndex` 단계의 자리를 들고, 판정은 이번 프레임에 움직인 자리로 한다.
         * @details 60 m/s 로 달리는 몸이 두 프레임(1/60 초) 움직이는 거리다. 순간이동한 몸은 다음 프레임부터 찾는다.
         */
        static constexpr float32 kMoveMargin = 2.0f;

        /**
         * @brief @p key 를 주인의 씬 컴포넌트 자리로 @p layer 에 올립니다. 이미 올랐으면 반 크기만 맞춥니다(차례는 처음 올린 때 그대로다).
         * @details 등록 전이거나 씬 컴포넌트가 없으면 할 일이 없다. 틱 안이면 부르지 않는다(색인은 게임 스레드, 틱 밖에서만 고친다).
         */
        static void syncEntry( Component& key, const SpatialGridLayerDesc& layer, float32 extent, SlotHandle& inoutEntry );
        /** @brief 항목을 뺍니다. 오르지 않았으면 할 일이 없습니다. */
        static void removeEntry( GameObjectManager& manager, SlotHandle& inoutEntry );

        /**
         * @brief @p center 에서 평면 거리 @p radius 안일 수 있는 항목의 열쇠를 올린 순서로 담습니다(먼저 비운다). 꺼진 컴포넌트는 빠지고, 삭제 대기는 부르는 쪽이 거른다.
         * @param outListKey `vector<Component*>` 나 `small_vector<Component*, N>`.
         */
        template <typename KeyList>
        static void collectNear( const GameObjectManager& manager, const SpatialGridLayerDesc& layer, const float3& center, float32 radius, KeyList& outListKey )
        {
            outListKey.clear();
            const SceneSpatialGridSubsystem& grid = manager.getSubsystem<SceneSpatialGridSubsystem>();
            if ( grid.isActive( layer ) == false )
                return; // 오른 항목이 하나도 없던 층이다
            float32 planeX{ 0.0f };
            float32 planeY{ 0.0f };
            SceneSpatialGridSubsystem::projectToPlane( layer, center, planeX, planeY );
            const float32 half = radius + kMoveMargin;
            grid.query( layer, planeX - half, planeY - half, planeX + half, planeY + half, outListKey );
        }
    };
} // namespace sw
