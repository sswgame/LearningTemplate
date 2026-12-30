/**
 * @file StressTestPrefabField.h
 * @brief 아무 프리팹이나 N 개를 격자로 세우고 갈아 끼우는 벤치 부하입니다(`-gv_stressTestPrefab`). 격자 배치는 캐릭터 벤치와 함께 씁니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /**
     * @struct StressTestGridLayout
     * @brief N 개를 열과 행으로 세우는 배치입니다. 첫 행이 원점의 X 축에 걸치고 뒤 행은 +Z 로 멀어집니다(카메라는 -Z 쪽).
     */
    struct StressTestGridLayout
    {
        uint32  _count{ 1 };
        uint32  _columns{ 1 };
        float32 _spacing{ 0.0f };

        /** @brief 배치를 만듭니다. @p columns 가 0 이거나 @p count 보다 크면 한 줄이고, @p count 0 은 1 로 봅니다(카메라 맞춤이 나눗셈에 쓴다). */
        static StressTestGridLayout make( uint32 count, uint32 columns, float32 spacing )
        {
            StressTestGridLayout layout;
            layout._count   = MathUtil::max( count, 1u );
            layout._columns = columns == 0 ? layout._count : MathUtil::min( columns, layout._count );
            layout._spacing = spacing;
            return layout;
        }

        /** @brief @p index 번째의 바닥 위치입니다. */
        float3 computePosition( uint32 index ) const
        {
            const float32 origin = -0.5f * static_cast<float32>( _columns - 1 ) * _spacing;
            return float3{ origin + static_cast<float32>( index % _columns ) * _spacing, 0.0f, static_cast<float32>( computeRow( index ) ) * _spacing };
        }

        /** @brief 첫 행에서 마지막 행까지의 거리입니다(한 줄이면 0). */
        float32 computeDepth() const { return static_cast<float32>( computeRow( _count - 1 ) ) * _spacing; }

        /** @brief 한 행의 반폭입니다. @p minimum 보다 작아지지 않습니다(하나만 세워도 화면에 여유가 남게). */
        float32 computeHalfExtent( float32 minimum ) const { return MathUtil::max( minimum, 0.5f * static_cast<float32>( _columns ) * _spacing ); }

    private:
        /** @brief @p index 번째가 서는 행입니다(첫 행이 0). */
        uint32 computeRow( uint32 index ) const { return index / _columns; }
    };

    /**
     * @class StressTestPrefabField
     * @brief `-gv_stressTestPrefab=<경로>` 를 `-gv_stressTestPrefabCount=N` 개 세웁니다. 캐릭터 벤치와 달리 골격 메시를 요구하지 않습니다.
     * @details 오브젝트는 씬이 갖고 여기에는 핸들만 있습니다 — 씬이 통째로 바뀌어도 해제된 주소를 건드리지 않습니다(`StressTestScene::_listBenchMesh` 와 같은 이유).
     */
    class StressTestPrefabField
    {
    public:
        StressTestPrefabField();

        /** @brief 시작 인자가 프리팹 부하를 요청했으면 true 입니다. */
        static bool isRequested();

        /**
         * @brief 인자의 프리팹을 정사각에 가까운 격자로 세웁니다.
         * @param defaultSpacing `-gv_stressTestPrefabSpacing` 이 0 일 때의 간격(m)입니다.
         * @return 경로나 개수가 비었거나 프리팹을 세우지 못하면 오류를 남기고 false 입니다. 세운 만큼은 `despawn` 이 치웁니다.
         */
        [[nodiscard]] bool spawn( GameObjectManager& objects, float32 defaultSpacing );
        /** @brief 세운 오브젝트를 지우고 지운 수를 반환합니다. @p pObjects 가 nullptr 이면 목록만 비웁니다. 멱등입니다. */
        uint32 despawn( GameObjectManager* pObjects );
        /** @brief 가장 오래된 @p churnCount 개를 지우고 같은 자리에 새로 세웁니다. */
        void churn( GameObjectManager& objects, uint32 churnCount );

        /** @brief 세운 격자입니다. 카메라 맞춤이 읽습니다. */
        const StressTestGridLayout& getLayout() const { return _layout; }

    private:
        /** @brief @p index 번째 자리에 하나를 세웁니다. 세우지 못하면 오류를 남기고 무효 핸들입니다. */
        GameObjectHandle spawnAt( GameObjectManager& objects, uint32 index ) const;

    private:
        string                   _prefabPath;
        StressTestGridLayout     _layout;
        uint32                   _churnCursor; ///< 다음에 갈아 끼울 자리(차례로 돌므로 늘 가장 오래된 것이다)
        vector<GameObjectHandle> _listObject;  ///< 자리 번호마다 지금 서 있는 오브젝트
    };
} // namespace sw
