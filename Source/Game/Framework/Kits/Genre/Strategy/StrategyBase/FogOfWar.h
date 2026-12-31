/**
 * @file FogOfWar.h
 * @brief 팀 시야(전장의 안개)입니다. 팀마다 셀의 안개 상태를 들고, 다시 칠합니다. RTS 와 공격로 대전이 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Math/Math.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class Archive;

    /** @brief 안개의 상태입니다. */
    ENUM()
    enum class FogVisibility : uint8
    {
        Unexplored = 0,
        Explored, ///< 본 적이 있다(지형과 마지막으로 본 건물)
        Visible,
        Count,
    };

    /**
     * @class FogOfWar
     * @brief 팀마다 셀의 `FogVisibility` 를 담습니다. 칠하기는 시야원 목록을 받는 `repaint` 하나입니다.
     * @details 무엇이 시야를 내는지(유닛 · 건물 · 주인)는 월드가 정한다 — 이 클래스는 셀 상태와 다시 칠할 때(`_repaintTimer`)만 든다.
     *          `RTSSimulation` 에서 뗐다(시야 상태 묶음이 유닛 · 명령과 따로 저장 · 복원된다). 팀 수는 플레이어를 더할 때 늘고 줄지 않는다.
     */
    class SW_KIT_BASE_API FogOfWar
    {
    public:
        /** @brief 격자 크기로 비웁니다. 팀은 없습니다. */
        void reset( int32 width, int32 height );
        /** @brief 팀 수를 적어도 @p teamCount 로 늘립니다. 새 팀은 모두 `Unexplored` 입니다. */
        void  ensureTeamCount( int32 teamCount );
        int32 getTeamCount() const { return static_cast<int32>( _listTeamCell.size() ); }

        /** @brief 시간을 흘리고, 다시 칠할 때가 되었으면 다음 간격 @p interval 을 걸고 true 를 돌려줍니다. */
        [[nodiscard]] bool updateRepaintTimer( GameSeconds frameTime, Duration interval );
        /** @brief 시야원 하나입니다. 팀 @c _team(`getTeamCount` 미만)에게 @c _center 셀 둘레 반경 @c _radius(셀) 원이 보입니다. */
        struct Sight
        {
            int2    _center{};
            float32 _radius{ 0.0f };
            int32   _team{ 0 };
        };
        /** @brief 모든 팀의 `Visible` 셀을 `Explored` 로 내리고 @p listSight 의 원을 `Visible` 로 칠합니다. 격자 밖은 자릅니다. 행마다 워커에 나누며 목록 순서는 결과에 들지 않습니다. */
        void repaint( const vector<Sight>& listSight );

        /** @brief 셀의 상태입니다. 팀이나 셀이 범위 밖이면 `Unexplored` 입니다. */
        FogVisibility get( int32 team, const int2& cell ) const;

        /**
         * @brief 팀마다의 셀 상태와 다시 칠하기 타이머를 씁니다.
         *        `writeState` 가 쓴 바이트를 읽습니다. 셀 수가 지금 격자와 다르거나, 셀 값이 범위 밖이거나 데이터가 깨졌으면 false 이고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        vector<vector<uint8>> _listTeamCell; ///< 팀마다 셀의 FogVisibility
        GridTopology          _topology{};
        Countdown             _repaintTimer{};
    };
} // namespace sw
