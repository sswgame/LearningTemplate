/**
 * @file EditorTimeline.h
 * @brief 시간축 위젯입니다. 눈금자 · 재생 머리 · 문지르기 · 확대/이동 몸짓 · 구간 선택 · 트랙 행을 그리고, 행 내용은 패널이 주는 트랙 자료(`IEditorTimelineTrackSource`)로 받습니다.
 * @details 언리얼 STimeSlider(눈금자 · 재생 머리)와 SSequencer 트랙 영역(행마다 키 · 섹션)의 자리다. 시각 단위는 부르는 쪽이 정한다(시퀀서는 프레임, 미리보기 재생 막대는 초).
 *          보이는 범위는 패널 모델이 들고(`EditorTimeline::_viewBegin` · `_viewEnd`) 위젯은 확대 · 이동 요청만 결과로 돌려준다. 시퀀서의 정수 프레임 보기처럼 범위 규칙이 패널마다 다르기 때문이다.
 *          쓰는 곳: 시퀀서(눈금자 · 컷 차선 · 키 트랙 · 구간 항목 띠), 미리보기 창 재생 막대(`EditorPreviewPanel`), 애니메이션 되감기 · UI 미리보기 애니메이션 · 입력 리플레이 막대(눈금자만),
 *          NPC 일정(분 단위 시계 눈금 · 계획 구간 트랙), 페어드 애니메이션(역할 구간 · 알림 키 트랙), 프로파일러 타임라인(스레드 행 · 구간 그래프, 끌기 = 이동).
 *          패널마다 다른 몫은 정책으로 받는다: 트랙 종류(`IEditorTimelineTrackSource`), 눈금 단위(`EditorTimelineScale`), 맞춤 걸음(`_snap`), 끌기(`EditorTimelineDrag`),
 *          보이는 범위 규칙(결과의 확대 · 이동 요청을 패널이 적용하거나 버린다).
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"

#include "Editor/Common/EditorExports.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/Widgets/Model/EditorTimelineState.h"

#include "Engine/Input/SelectionMode.h"

namespace sw::editor
{
    /** @brief 그린 뒤 패널이 적용할 일입니다. */
    struct EditorTimelineResult
    {
        float64                _time;             ///< 옮긴 재생 머리(`_bTimeChanged` 일 때, 맞춘 값)
        float64                _scrollDelta;      ///< 보이는 범위를 옮길 양(패널 단위, Shift+휠 · 가로 휠)
        float32                _zoomFactor;       ///< 1 이 아니면 보이는 폭을 이 배로(Ctrl+휠, 1 보다 작으면 확대)
        float32                _zoomAnchor;       ///< 확대해도 제자리에 남을 자리(0..1)
        uint8                  _bTimeChanged : 1; ///< 눌러 · 끌어 · 쳐 넣어 재생 머리를 옮겼다
        [[maybe_unused]] uint8 _reserved     : 7;

        EditorTimelineResult();
    };

    /** @brief 행의 키 하나입니다. */
    struct SW_EDITOR_API EditorTimelineKey
    {
        float64                _time;
        uint8                  _bSelected : 1; ///< 선택 색으로 그리고, 끌면 고른 키가 모든 행에서 함께 움직인다
        [[maybe_unused]] uint8 _reserved  : 7;

        EditorTimelineKey( float64 time, bool bSelected );
    };

    /** @brief 행의 구간(섹션) 하나입니다. [`_begin`, `_end`) 를 칠한다. */
    struct SW_EDITOR_API EditorTimelineSection
    {
        float64                _begin;
        float64                _end;
        uint32                 _color;  ///< 고르지 않았을 때의 칠(ImGui 32 비트 색)
        const utf8*            _pLabel; ///< 칸 안에 적을 글(칸보다 길면 잘린다). 없으면 nullptr
        uint8                  _bSelected : 1;
        [[maybe_unused]] uint8 _reserved  : 7;

        EditorTimelineSection( float64 begin, float64 end, uint32 color, const utf8* pLabel, bool bSelected );
    };

    /** @brief 행 내용 칸을 누른 자리입니다. */
    struct EditorTimelinePress
    {
        static constexpr int32 kNoIndex = -1; ///< 누른 키 · 구간이 없다

        float64       _time;          ///< 누른 시각(맞춘 값)
        float64       _keyTime;       ///< 누른 키의 시각(`_keyIndex` 가 0 이상일 때)
        int32         _keyIndex;      ///< 누른 키(`collectRow` 순서, 없으면 `kNoIndex`). 키를 누르면 재생 머리는 그대로이고 끌기가 시작된다
        int32         _sectionIndex;  ///< 누른 구간(`collectRow` 순서, 없으면 `kNoIndex`). 구간을 끌 수 있는 행이면 재생 머리는 그대로이고 끌기가 시작된다
        SelectionMode _selectionMode; ///< 누를 때의 수정 키로 고른 선택 모드(`SelectionModeInfo::fromModifiers`)

        EditorTimelinePress();
    };

    /** @brief 행 내용 칸의 화면 자리와 보이는 범위입니다(그래프 그리기 콜백이 받는다). */
    struct EditorTimelineRowArea
    {
        float32 _left;
        float32 _top;
        float32 _right;
        float32 _bottom;
        float64 _viewBegin;
        float64 _viewEnd;

        /** @brief 시각 @p time 의 화면 x 입니다. */
        [[nodiscard]] float32 computeX( float64 time ) const;
    };

    /**
     * @brief 트랙 행을 주는 쪽입니다(패널이 구현한다). 행마다 이름 열 · 키 · 구간 · 그래프와 누름 처리를 맡는다.
     * @details 위젯은 행 내용 칸 하나를 항목(InvisibleButton)으로 두고 바로 뒤에 `recordRowMark` 를 부른다. 시나리오 표시가 그 칸에 찍힌다.
     */
    class IEditorTimelineTrackSource
    {
    public:
        virtual ~IEditorTimelineTrackSource() = default;

        virtual int32 getRowCount() const = 0;
        /** @brief 행 높이(글자 줄 수)입니다. */
        virtual float32 getRowHeightLines( int32 /*row*/ ) const { return 1.0f; }
        /** @brief 이름 열을 그립니다(커서는 행 왼쪽 위, 폭 @p width 안). */
        virtual void drawRowLabel( int32 row, float32 width ) = 0;
        /** @brief 행의 키와 구간을 담습니다(둘 다 빈 채로 받는다). */
        virtual void collectRow( int32 row, vector<EditorTimelineKey>& outListKey, vector<EditorTimelineSection>& outListSection ) = 0;
        /** @brief 구간 위 · 키 아래에 그릴 그래프입니다(커브 · 막대 · 프로파일러 구간). 창의 그리기 목록에 @p area 안으로 그린다. 직전 항목은 행 내용 칸이다(`ImGui::IsItemHovered`). */
        virtual void drawRowGraph( int32 /*row*/, const EditorTimelineRowArea& /*area*/ ) {}
        /** @brief 행 내용 칸을 눌렀습니다. 키 · 끌 수 있는 구간을 누르지 않았으면 위젯이 재생 머리를 누른 시각으로 옮긴다. */
        virtual void onRowPressed( int32 row, const EditorTimelinePress& press ) = 0;
        /** @brief 고른 키를 끌어 놓았습니다(@p delta 는 맞춘 시각 차이고 0 이 아니다). 놓을 때 한 번이라 되돌리기 한 단계다. */
        virtual void onKeysMoved( float64 /*delta*/ ) {}
        /** @brief 이 행의 구간을 끌 수 있으면 true 입니다. 구간을 누르면 재생 머리 대신 구간 끌기가 시작된다. */
        virtual bool allowsSectionDrag( int32 /*row*/ ) const { return false; }
        /** @brief 구간 @p sectionIndex 를 끌어 놓았습니다(@p target 은 구간 · 시작 · 끝 가장자리, @p delta 는 맞춘 시각 차이고 0 이 아니다). 놓을 때 한 번이다. */
        virtual void onSectionMoved( int32 /*row*/, int32 /*sectionIndex*/, EditorTimelineDragTarget /*target*/, float64 /*delta*/ ) {}
        /** @brief 행 내용 칸(마지막 항목)에 자체 시험 표시를 찍습니다. */
        virtual void        recordRowMark( int32 /*row*/ ) const {}
        virtual const utf8* findRowTooltip( int32 /*row*/ ) const { return nullptr; }
        /** @brief 키 · 구간이 없을 때 칸 안에 적을 안내입니다(이유와 할 일 한 문장). */
        virtual const utf8* findRowEmptyHint( int32 /*row*/ ) const { return nullptr; }
    };

    /**
     * @brief 눈금 단위 정책입니다. 눈금 글 꼴과 눈금 걸음 후보를 패널이 정한다(언리얼 Sequencer 의 표시 형식 · 격자 간격 계산 자리).
     * @details 없으면 printf `_pValueFormat` 과 1 · 2 · 5 × 10^n 걸음이다. 시계(분 단위)처럼 60 진수 눈금이 맞는 단위가 이것을 준다.
     */
    struct EditorTimelineScale
    {
        using FormatFn = void ( * )( float64 time, utf8* pOut, size_t capacity );

        FormatFn       _pFormat{};      ///< 눈금 글을 쓴다. 없으면 `_pValueFormat`
        const float64* _pArrTickStep{}; ///< 눈금 걸음 후보(오름차순). 가장 큰 것보다 넓어야 하면 그 걸음의 정수배
        uint32         _tickStepCount{ 0 };
    };

    /** @brief 시각 열(눈금자 · 행)을 누르고 끌 때 하는 일입니다. */
    enum class EditorTimelineDrag : uint8
    {
        Scrub, ///< 재생 머리를 옮긴다(문지르기). Ctrl+휠이 확대다(언리얼 Sequencer · 유니티 Timeline)
        Pan,   ///< 보이는 범위를 옮기고 재생 머리를 그리지 않는다. 휠만으로 확대한다(언리얼 Insights 타이밍 뷰 · 유니티 Profiler Timeline)
    };

    /**
     * @brief 시간축 위젯 한 번 그리기의 범위 · 재생 머리 · 배치와 그 그리기입니다. 시각은 모두 패널 단위다. 프레임 사이 값(키 끌기 · 구간 선택 · 시각 입력 칸)은 패널이 든 `EditorTimelineState` 다.
     * @details 눈금자를 누르거나 끌면 재생 머리가 따라오고(문지르기), Shift+끌기는 구간을 고르고, Ctrl+누름은 시각을 쳐 넣는 칸을 연다(ImGui 슬라이더의 Ctrl+누름과 같다).
     *          눈금자와 행 위의 Ctrl+휠은 포인터 자리를 두고 확대 · 축소, Shift+휠(가로 휠)은 이동이다(언리얼 Sequencer · 유니티 Timeline).
     */
    struct SW_EDITOR_API EditorTimeline
    {
        const utf8*                _pID{ "##timeline" };                  ///< ImGui id 범위
        float64                    _viewBegin{ 0.0 };                     ///< 보이는 범위 시작
        float64                    _viewEnd{ 1.0 };                       ///< 보이는 범위 끝
        float64                    _rangeBegin{ 0.0 };                    ///< 재생 머리가 갈 수 있는 범위 시작
        float64                    _rangeEnd{ 1.0 };                      ///< 재생 머리가 갈 수 있는 범위 끝
        float64                    _time{ 0.0 };                          ///< 재생 머리
        float64                    _snap{ 0.0 };                          ///< 누르고 끈 시각을 이 걸음에 맞춘다(0 이면 연속)
        EditorWidth                _labelWidth{ EditorWidth::inherit() }; ///< 이름 열 폭(`inherit` 면 없음). 눈금자와 행이 같은 값이어야 시각 열이 맞는다
        EditorWidth                _width{ EditorWidth::inherit() };      ///< 전체 폭(`inherit` · `fill` 이면 남은 폭, `fillLeaving` 이면 그만큼 남긴 폭)
        const utf8*                _pValueFormat{ "%.0f" };               ///< 눈금 글과 Ctrl+누름 입력 칸의 숫자 형식(printf)
        const utf8*                _pTimeLabelFormat{};                   ///< 눈금자 이름 열에 적는 지금 시각(printf). 없으면 적지 않는다
        const utf8*                _pMark{};                              ///< 눈금자의 자체 시험 표시
        const utf8*                _pTooltip{};                           ///< 눈금자 툴팁
        const EditorTimelineScale* _pScale{};                             ///< 눈금 단위 정책. 없으면 기본(`EditorTimelineScale` 참고)
        EditorTimelineDrag         _drag{ EditorTimelineDrag::Scrub };    ///< 끌기 정책

        /** @brief 눈금자(이름 열의 지금 시각 · 눈금 · 고른 구간 · 재생 머리)를 그립니다. */
        [[nodiscard]] EditorTimelineResult drawRuler( EditorTimelineState& state ) const;
        /** @brief @p source 의 행(이름 열 · 키 · 구간 · 그래프)과 그 위를 지나는 재생 머리를 그립니다. */
        [[nodiscard]] EditorTimelineResult drawTracks( EditorTimelineState& state, IEditorTimelineTrackSource& source ) const;
    };
} // namespace sw::editor
