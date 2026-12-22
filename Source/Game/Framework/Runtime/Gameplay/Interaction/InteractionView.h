/**
 * @file InteractionView.h
 * @brief 상호작용 대상 고르기입니다. 거리, 시야각, 시야(가림)를 만족하는 후보 중 우선도가 가장 높고 가장 가까운 것을 고릅니다. 2D(XY 평면)와 3D 가 같은 계산을 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct InteractionCandidate;

    class GameObjectManager;

    /** @brief 거리와 각을 측정하는 공간입니다. */
    ENUM()
    enum class InteractionSpace : uint8
    {
        Space3D = 0, ///< 3 축 거리를 쓰고, 시선은 앞 방향이다
        Space2D      ///< XY 평면이다. Z 는 그리기 순서이므로 거리와 각에서 Z 를 뺀다
    };
} // namespace sw

namespace sw
{
    /** @brief 고르는 쪽(눈)입니다. */
    struct SW_GAME_API InteractionView
    {
        float3           _position{};
        float3           _forward{ 0.0f, 0.0f, 1.0f }; ///< 시선. 정규화하지 않아도 된다
        uint64           _objectID{ 0 };
        InteractionSpace _space{ InteractionSpace::Space3D };

        /** @brief 거리와 각만 보고 후보가 닿는지 판정합니다. 시야는 보지 않습니다. @p outDistance 는 공간에 맞춘 거리입니다. */
        static bool isInReach( const InteractionView& viewer, const InteractionCandidate& candidate, float32& outDistance );
        /**
         * @brief 닿고(`isInReach`) 보이는 후보 중 우선도가 가장 높고, 같으면 가장 가까운 것의 번호입니다. 보이는지는 @p pLineOfSightScene 이 있고 후보가 시야를 요구할 때만
         *        그 씬의 물리(`ScenePhysicsRaycastQuery::hasLineOfSight`)로 검사합니다.
         * @details 시야 질의는 거리와 각을 통과한 후보에만 가까운 순으로 한다. 광선 검사가 비싸기 때문이다. 고를 후보가 없으면 비어 있다.
         */
        static optional<int32> selectBest( const InteractionView& viewer, const vector<InteractionCandidate>& listCandidate, const GameObjectManager* pLineOfSightScene );
    };
} // namespace sw

namespace sw
{
    /** @brief 후보 하나입니다. */
    struct InteractionCandidate
    {
        float3  _position{};
        uint64  _objectID{ 0 };
        float32 _maxDistance{ 2.0f };
        float32 _maxAngle{ 0.0f }; ///< 라디안이며, 0 이면 검사하지 않는다
        int32   _priority{ 0 };    ///< 높을수록 먼저 고른다. 같으면 가까운 것을 고른다
        uint8   _bRequiresLineOfSight{ SW_TRUE };
    };

    /**
     * @brief 시야 없이 거리(`reach`)만 보고 눈 위치에서 가장 가까운 항목을 고르는 모으개입니다(후보와 항목의 번호를 짝으로 들고 있어 따로 맞출 필요가 없다).
     * @details 같은 거리는 `selectBest` 가 오브젝트 id 로 가르므로 모으는 순서를 정하지 않는다. 호출마다 지역으로 만들어 쓴다.
     */
    template <typename T>
    class NearestReachPicker
    {
    public:
        void add( T& item, const float3& position, uint64 objectID, float32 reach )
        {
            InteractionCandidate candidate;
            candidate._position             = position;
            candidate._objectID             = objectID;
            candidate._maxDistance          = reach;
            candidate._bRequiresLineOfSight = SW_FALSE;
            _listItem.push_back( &item );
            _listCandidate.push_back( candidate );
        }

        /** @brief 닿는 항목 중 가장 가까운 것입니다. 없으면 nullptr 입니다. */
        T* pick( const float3& viewerPosition ) const
        {
            InteractionView viewer;
            viewer._position           = viewerPosition;
            const optional<int32> pick = InteractionView::selectBest( viewer, _listCandidate, nullptr );
            return pick.has_value() ? _listItem[static_cast<size_t>( *pick )] : nullptr;
        }

    private:
        vector<T*>                   _listItem;
        vector<InteractionCandidate> _listCandidate;
    };
} // namespace sw
