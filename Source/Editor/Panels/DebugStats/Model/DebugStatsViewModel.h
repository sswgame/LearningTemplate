/**
 * @file DebugStatsViewModel.h
 * @brief Debug Stats 창의 ViewModel 입니다. 디버그 HUD 섹션 하나의 줄을 거르기 · 정렬해 내고, 오브젝트를 가리키는 줄을 누르면 고르고 씬 뷰 카메라를 옮깁니다.
 * @details 줄은 게임 HUD · `hud.print` 와 같은 섹션 본문이 적는다(`DebugHUDSectionLines`). 게임(UI) 스레드에서만 부른다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Object/GameObjectHandle.h"

namespace sw
{
    class DebugHUDSectionWriter;
} // namespace sw

namespace sw::editor
{
    /** @brief Debug Stats 표 한 줄입니다(그릴 값만). */
    struct DebugStatsTableRow
    {
        string _label{};
        string _value{};
        uint8  _bWarning{ SW_FALSE };
        uint8  _bLinked{ SW_FALSE }; ///< 누르면 그 오브젝트를 고른다
    };

    /** @brief 지도의 점 하나입니다(그릴 값만). 자리는 지도 칸 [0, 1]² 입니다. */
    struct DebugStatsMapDot
    {
        float2 _position{};
        uint32 _levelIndex{ 0 }; ///< 0 은 영속 레벨
    };

    /** @brief Debug Stats 창이 한 프레임 그릴 값입니다. */
    struct DebugStatsViewState
    {
        vector<string>             _listSection{}; ///< 섹션 이름
        uint32                     _sectionIndex{ 0 };
        vector<DebugStatsTableRow> _listRow{};
        vector<DebugStatsMapDot>   _listMapDot{}; ///< `map` 섹션을 볼 때만 찹니다
    };

    /**
     * @class DebugStatsViewModel
     * @brief 파일 머리말 참고.
     */
    class DebugStatsViewModel
    {
    public:
        DebugStatsViewModel();
        ~DebugStatsViewModel();

        /** @brief @p deltaSeconds 를 더해 갱신 간격(4 Hz)이 지났거나 보기가 바뀌었으면 줄을 다시 짓고 @p outState 를 채웁니다. */
        void gather( DebugStatsViewState& outState, float32 deltaSeconds );
        /** @brief 볼 섹션을 `DebugStatsViewState::_listSection` 번호로 고릅니다. */
        void selectSection( uint32 index );
        /** @brief 줄 이름에 @p filter 가 든 줄만 냅니다(대소문자 무시). */
        void setFilter( string_view filter );
        /** @brief 0 번 칸(이름) · 1 번 칸(값)으로 정렬합니다. */
        void setSort( uint32 column, SortOrder order );
        /** @brief 표의 @p row 줄이 가리키는 오브젝트를 고르고 디버그 대상으로 삼고 씬 뷰 카메라를 옮깁니다. 가리키는 것이 없거나 사라졌으면 false 입니다. */
        bool selectRow( uint32 row );
        /** @brief 지도 칸 좌표 @p target 근처(@p maxDistance)의 점을 `selectRow` 처럼 고릅니다. 가까운 점이 없으면 false 입니다. */
        bool selectMapPoint( const float2& target, float32 maxDistance );

    private:
        static constexpr uint32 kUnsorted = 0xFFFFFFFFu;

        void rebuild( DebugStatsViewState& outState );
        void rebuildMap( DebugStatsViewState& outState );
        bool selectObject( GameObjectHandle handle );

    private:
        unique_ptr<DebugHUDSectionWriter> _pWriter;
        vector<GameObjectHandle>          _listRowObject; ///< 마지막으로 낸 줄과 같은 번호
        vector<float2>                    _listMapPosition;
        vector<GameObjectHandle>          _listMapObject; ///< `_listMapPosition` 과 같은 번호
        string                            _filter;
        Duration                          _refreshTimer;
        uint32                            _sectionIndex;
        uint32                            _sortColumn;
        SortOrder                         _sortOrder;
        uint8                             _bDirty;
    };
} // namespace sw::editor
