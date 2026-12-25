/**
 * @file ScheduleDebugViewModel.h
 * @brief NPC 일정 디버그 창의 모델 — 살아 있는 일정 시스템 고르기, 고른 NPC, 미리 볼 시각(시계 따라가기), 오늘 타임라인 행 · 설명 글, 감시 값 게시. ImGui 를 모릅니다.
 * @details 패널(`ScheduleDebugPanel`)은 목록 · 슬라이더 · 표 · 접는 머리를 그리기만 한다 — 에디터 `Panels/<패널>/Model` 과 같은 선이다(언리얼 StateTree 디버거의 추적 상태와
 *          Slate 뷰가 나뉜 것과 같다). 일정 시스템은 바꾸지 않고 읽기 질의만 쓴다. 시스템은 그리기마다 다시 찾는다(포인터는 그 프레임 안에서만 쓴다).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/fixed_string.h"

// NPC 하루 계획(`ScheduleSimulation::getPlan`)을 일정 디버그 창의 표 행으로 바꾸는 화면 없는 변환입니다. ImGui 를 모릅니다.시각은 그날의 분입니다.
namespace sw
{
    struct ScheduleSegment;
} // namespace sw

namespace sw::editor
{
    /** @brief 타임라인 표의 한 행입니다. */
    struct ScheduleTimelineRow
    {
        string _time{};              ///< "08:00-12:00"
        string _travel{};            ///< "07:40 -> 07:55"(이동이 없으면 빈 글)
        string _place{};             ///< 지역 이름, 없으면 좌표
        string _activity{};          ///< 활동 이름
        string _source{};            ///< "Routine 'work'"
        int32  _segmentIndex{};      ///< 일정 구간 번호(줄을 만들 때 채운다)
        int32  _startMinute{};       ///< 칸 시작(그날의 분). 시간축 트랙의 구간 왼쪽 끝
        int32  _endMinute{};         ///< 칸 끝(그날의 분, 끝 제외)
        bool   _bActive{ SW_FALSE }; ///< 미리 보는 시각을 덮는 칸
        bool   _bPast{ false };      ///< 계획을 세운 시각보다 앞에 끝난 칸
    };

    /**
     * @struct ScheduleTimelineRows
     * @brief 계획 → 표 행 변환입니다.
     */
    struct ScheduleTimelineRows
    {
        using ClockText = fixed_string<constant::buffer::kMax16>;
        /** @brief 하루 시간축의 눈금 걸음(분)입니다. 60 진수라 1 · 2 · 5 × 10^n 대신 이것을 쓴다(일정 디버그 창과 일정 편집 창이 같은 눈금이다). */
        static constexpr float64 kArrClockTickStep[] = { 1.0, 5.0, 15.0, 30.0, 60.0, 120.0, 180.0, 360.0, 720.0 };

        /** @brief 그날의 분을 "HH:MM" 으로 씁니다. 하루를 넘는 값은 하루로 접습니다. 눈금 · 행마다 부르므로 힙을 쓰지 않는다. */
        static ClockText formatClock( int32 minuteOfDay );
        /** @brief 눈금 글을 "HH:MM" 으로 씁니다(시간축 위젯의 눈금 서식 함수 꼴 — `EditorTimelineScale::FormatFunction`). */
        static void formatClockTick( float64 minute, utf8* pOut, size_t capacity );
        /** @brief @p minuteOfDay 를 덮는 칸의 번호입니다(시작 포함, 끝 제외). 없으면 비어 있습니다. */
        static optional<int32> findSegmentAt( const vector<ScheduleSegment>& listSegment, int32 minuteOfDay );
        /** @brief @p listSegment 를 행으로 바꿉니다. @p previewMinute 를 덮는 칸이 `_bActive` 입니다. */
        static void populate( const vector<ScheduleSegment>& listSegment, int32 previewMinute, vector<ScheduleTimelineRow>& outListRow );
    };
} // namespace sw::editor

namespace sw
{
    class ScheduleSimulation;
} // namespace sw

namespace sw::editor
{
    /** @brief 자동화 감시 값이 읽는 값입니다. 창이 그릴 때마다 게시합니다(게임 스레드). 창이 닫히면 마지막 값이 남습니다. 값은 패널 인스턴스의 것이라 에디터마다 따로입니다. */
    struct ScheduleDebugWatchValues
    {
        uint32 _npcCount{ 0 };         ///< 고른 일정 시스템의 NPC 수
        uint32 _timelineRowCount{ 0 }; ///< 고른 NPC 의 오늘 타임라인 줄 수(고른 NPC 가 없으면 0)
    };

    /** @brief 창이 한 프레임 그릴 값입니다(`ScheduleDebugViewModel::gather`). 값만 담는다 — 일정 시스템 포인터를 들지 않는다. */
    struct ScheduleDebugViewState
    {
        vector<string>              _listNPC;            ///< 고른 시스템의 NPC id(시스템 안 번호 순서)
        vector<ScheduleTimelineRow> _listRow;            ///< 고른 NPC 의 오늘 타임라인(미리 볼 시각 기준)
        string                      _explanation;        ///< "지금 왜 이 행동인가"(접는 머리가 열려 있을 때만 채운다)
        string                      _rawTimeline;        ///< 날 것 타임라인 글(접는 머리가 열려 있을 때만 채운다)
        int32                       _systemCount{ 0 };   ///< NPC 가 있는 살아 있는 일정 시스템 수
        int32                       _systemIndex{ 0 };   ///< 고른 시스템 번호
        optional<int32>             _selectedNPC{};      ///< 고른 NPC 의 `_listNPC` 번호. 없으면 비어 있다
        int32                       _previewMinute{ 0 }; ///< 미리 볼 시각(그날의 분)
        int32                       _nowMinute{ 0 };     ///< 게임 시각(그날의 분)
        int32                       _day{ 0 };           ///< 게임 날짜
        uint8                       _bHasSystem{ SW_FALSE };
        uint8                       _bPlayStopped{ SW_FALSE }; ///< 에디터 플레이가 멈춰 있다(빈 상태의 "플레이" 단추)
        uint8                       _bFollowClock{ SW_FALSE };
    };

    /**
     * @class ScheduleDebugViewModel
     * @brief NPC 일정 디버그 창의 ViewModel 입니다 — 그리기마다 `gather` 가 값을 모으고, 창은 의도를 명령으로 넘깁니다. 파일 머리말 참고.
     * @details 일정 시스템 포인터는 `gather` 안에서만 쓴다(시스템은 매번 `ScheduleSimulation::collectLiveSystems` 로 다시 찾는다).
     */
    class ScheduleDebugViewModel
    {
    public:
        ScheduleDebugViewModel();

        /** @brief 살아 있는 일정 시스템을 다시 모아 이번 프레임 값을 @p outState 에 채우고 감시 값을 게시합니다. 창이 그리기 맨 앞에서 한 번 부릅니다. */
        void gather( ScheduleDebugViewState& outState );

        /** @brief 시스템 @p systemIndex 를 고릅니다(범위 밖이면 다음 `gather` 가 첫 시스템으로 둔다). */
        void selectSystem( int32 systemIndex ) { _systemIndex = systemIndex; }
        /** @brief NPC @p npcID 를 고릅니다. */
        void selectNPC( string_view npcID ) { _selectedNPC = hashed_string( npcID ); }
        /** @brief 미리 볼 시각이 게임 시계를 따라갈지 정합니다. */
        void setFollowClock( bool bFollow ) { _bFollowClock = bFollow; }
        /** @brief 미리 볼 시각을 @p minute 으로 두고 시계 따라가기를 끕니다(슬라이더). */
        void setPreviewMinute( int32 minute );
        /** @brief 설명 · 날 것 타임라인 글을 보이는지 알립니다(보기 상태 — 기록하지 않는다). 다음 `gather` 부터 보이는 글만 짓는다. */
        void setTextShown( bool bExplanation, bool bRawTimeline );

        const ScheduleDebugWatchValues& getPublished() const { return _published; }

    private:
        vector<const ScheduleSimulation*> _listActiveSystem; ///< NPC 가 있는 살아 있는 시스템. `gather` 안에서만 쓴다
        hashed_string                     _selectedNPC;
        int32                             _systemIndex;
        int32                             _previewMinute;
        uint8                             _bFollowClock      : 1;
        uint8                             _bExplanationShown : 1;
        uint8                             _bRawTimelineShown : 1;
        ScheduleDebugWatchValues          _published; ///< 감시 값이 읽는 게시 값
    };
} // namespace sw::editor
