/**
 * @file ProfilerTimelineViewModel.h
 * @brief 프로파일러 패널 Timeline · Call Tree 탭의 상태와 명령입니다 — 최근 프레임 모으기, Freeze, 보이는 범위(확대 · 이동), 배치, 트레이스 저장 · 불러오기 · 검색, 호출 트리(ImGui 없음).
 * @details 두 탭은 같은 녹화(`ProfilerTimeline`)와 같은 최근 프레임 수를 쓴다. 그리기와 입력 읽기는 `ProfilerPanel` 이 하고, 여기에는 화면 좌표가 아닌
 *          픽셀 폭 · 배율만 들어온다. 긴 시간축 분석은 외부 Tracy 뷰어가 맡는다(언리얼 Insights · 유니티 Profiler Timeline 의 빠른 확인용 자리).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Diagnostics/ProfilerTimeline.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/TimePoint.h"

#include "Dev/Tools/Profiling/ProfilerTraceFile.h"

#include "Editor/Panels/Diagnostics/Profiler/Model/ProfilerCallNode.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FrameProfilerSubsystem;
} // namespace sw

// 프로파일러 패널 Timeline 탭의 배치 계산입니다 — 사건을 화면 x 범위 · 스레드 줄 · 겹으로 바꿉니다(ImGui 없음, EditorTest 가 본다).
namespace sw::editor
{
    /** @brief 그릴 사각형 하나입니다. x 는 보이는 폭 안으로 잘린 픽셀이고, 줄 · 겹으로 y 를 정합니다. */
    struct ProfilerTimelineRect
    {
        float32 _x0{ 0.0f };
        float32 _x1{ 0.0f };
        uint32  _threadIndex{ 0 };        ///< `ProfilerTimelineThread` 목록의 번호
        uint32  _eventIndex{ 0 };         ///< 그 스레드 `_listEvent` 의 번호
        uint16  _depth{ 0 };              ///< 겹(바깥 구간 0)
        uint8   _bShowsLabel{ SW_FALSE }; ///< 이름을 쓸 만큼 넓다
        uint8   _bMatched{ SW_TRUE };     ///< 검색어와 맞는다(`layout` 이 정한다)
    };

    /** @brief Timeline 탭의 배치 계산입니다. 보이는 시간 범위(나노초)를 폭(픽셀)에 펼칩니다. */
    struct ProfilerTimelineLayout
    {
        /** @brief 이 폭(픽셀) 아래의 사각형은 이름을 쓰지 않습니다. */
        static constexpr float32 kMinLabelWidthPixels = 24.0f;
        /** @brief 사각형의 최소 폭(픽셀)입니다. 짧은 구간도 한 픽셀은 보이게 합니다. */
        static constexpr float32 kMinRectWidthPixels = 1.0f;
        /** @brief 확대할 수 있는 가장 좁은 범위(나노초)입니다. */
        static constexpr uint64 kMinSpanNanos = 1000;

        /** @brief 시각 @p nanos 의 x(픽셀)입니다. 범위 밖이면 0 미만 · @p width 초과가 나옵니다. */
        static float32 computeX( uint64 nanos, uint64 visibleBegin, uint64 visibleEnd, float32 width );

        /**
         * @brief 보이는 범위와 겹치는 사건마다 사각형을 만듭니다. 범위 밖 사건은 빼고, 걸친 사건은 폭 안으로 자릅니다.
         * @param outListLaneCount 스레드마다 겹 수(가장 깊은 사건 + 1, 사건이 없으면 1)입니다.
         */
        static void layoutRects( const vector<ProfilerTimelineThread>& listThread, uint64 visibleBegin, uint64 visibleEnd, float32 width,
                                 vector<ProfilerTimelineRect>& outListRect, vector<uint16>& outListLaneCount );

        /** @brief @p pivotX(픽셀) 위치를 그대로 두고 범위를 @p factor 배로 줄이거나 늘립니다(1 보다 작으면 확대). 범위는 @p limitBegin · @p limitEnd 안에 둡니다. */
        static void zoom( uint64& inoutBegin, uint64& inoutEnd, float32 pivotX, float32 width, float32 factor, uint64 limitBegin, uint64 limitEnd );
        /** @brief 범위를 @p deltaPixels 만큼 옮깁니다(양수 = 화면을 오른쪽으로 끌기 = 이른 시각으로). 범위는 한도 안에 둡니다. */
        static void pan( uint64& inoutBegin, uint64& inoutEnd, float32 deltaPixels, float32 width, uint64 limitBegin, uint64 limitEnd );
    };

    class ProfilerCaptureViewModel;

    /** @brief 녹화 단추가 있는 탭입니다. 시작할 때 비우는 것이 다릅니다. */
    ENUM()
    enum class ProfilerRecordingView : uint8
    {
        Timeline = 0,
        CallTree,
    };

    /**
     * @class ProfilerTimelineViewModel
     * @brief 타임라인과 호출 트리가 보는 녹화 사건, 보이는 범위, 불러온 트레이스를 가집니다.
     */
    REFLECT( DevReflect )
    class ProfilerTimelineViewModel
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 탭에서 고를 수 있는 최근 프레임 수입니다. */
        static constexpr uint32 kArrFrameChoice[] = { 1, 4, 16 };
        /** @brief 불러온 트레이스 구간의 슬롯 번호가 시작하는 값입니다. 살아 있는 프로파일러 슬롯(`FrameProfilerSubsystem::kMaxScope` 미만)과 겹치지 않습니다. */
        static constexpr uint32 kLoadedSlotBase = 1u << 20;
        /** @brief 호출 트리의 형제 정렬 · 루트 목록을 다시 짓는 주기입니다. 합은 프레임마다 맞고 순서만 이 주기로 바뀐다(유니티 Hierarchy 처럼 줄이 매 프레임 튀지 않는다). */
        static constexpr Duration kCallTreeOrderInterval = Duration::fromMilliseconds( 250 );

        ProfilerTimelineViewModel();

        // ------------------------------------------------------------------------------
        // 0) View 가 부르는 판. 에디터의 엔진 프로파일러는 Model 안에서만 찾는다(MVVM 계약). 테스트는 녹화 · 프로파일러를 받는 판을 쓴다
        // ------------------------------------------------------------------------------
        /** @brief 엔진 프로파일러가 녹화 중이면 true 입니다. */
        [[nodiscard]] static bool isRecording();
        /** @brief 엔진 프로파일러로 `toggleRecording` 합니다. */
        void toggleRecording( ProfilerCaptureViewModel& inoutCapture, ProfilerRecordingView view );
        /** @brief 엔진 프로파일러의 녹화로 `collect` 합니다. 구간 이름(`findSlotName`)도 그 프로파일러에서 찾게 된다. */
        void collect();
        /** @brief 엔진 프로파일러의 녹화로 호출 트리를 지금 시각까지 맞춥니다(`updateCallTree`). 구간 이름도 그 프로파일러에서 찾게 된다. */
        void updateCallTree();
        /**
         * @brief 슬롯의 구간 이름입니다. 없으면 nullptr 입니다.
         * @details 불러온 트레이스의 슬롯(`kLoadedSlotBase` 이상)은 그 표를, 나머지는 마지막 `collect()` · `updateCallTree()` 가 찾은 프로파일러를 본다. 구간마다 불리므로 서비스를 다시 찾지 않는다.
         */
        const utf8* findSlotName( uint32 slot ) const;
        /** @brief 엔진 프로파일러 녹화에서 최근 @p frameCount 프레임에 구간을 남긴 스레드 수입니다(감시 값). 프로파일러가 없으면 비어 있습니다. */
        [[nodiscard]] static optional<uint32> countRecentThreads( uint32 frameCount );

        // ------------------------------------------------------------------------------
        // 1) 최근 프레임 수 · 녹화 · Freeze
        // ------------------------------------------------------------------------------
        uint32 getFrameCount() const { return _frameCount; }
        /** @brief 최근 프레임 수를 바꾸고 보이는 범위를 수집 구간에 맞춥니다. */
        void setFrameCount( uint32 frameCount );
        bool isTimelineFrozen() const { return _bTimelineFrozen == SW_TRUE; }
        /** @brief Freeze 면 녹화는 계속하고 화면만 멈춥니다. */
        void setTimelineFrozen( bool bFrozen ) { _bTimelineFrozen = bFrozen ? SW_TRUE : SW_FALSE; }
        /** @brief 보이는 범위가 다시 수집 구간을 따라가게 합니다. */
        void fit() { _bTimelineZoomed = SW_FALSE; }

        // ------------------------------------------------------------------------------
        // 2) 이번 프레임에 그릴 것
        // ------------------------------------------------------------------------------
        /** @brief 이번 프레임에 그릴 스레드입니다. 살아 있는 기록에 불러온 트레이스를 겹친 것입니다. */
        const vector<ProfilerTimelineThread>& getDrawThreads() const;
        /** @brief 보이는 범위의 프레임 경계입니다(`collect` 뒤). */
        const vector<uint64>& getFrameBegins() const { return _listFrameBegin; }
        uint64                getViewBegin() const { return _viewBegin; }
        uint64                getViewEnd() const { return _viewEnd; }

        /** @brief 보이는 범위의 사건을 폭 @p trackWidth 픽셀에 배치합니다. 결과는 `getRects` · `getLaneCounts` 입니다. */
        void                                layout( float32 trackWidth );
        const vector<ProfilerTimelineRect>& getRects() const { return _listRect; }
        /** @brief 스레드마다 겹친 레인 수입니다(`layout` 뒤, `getDrawThreads` 와 같은 순서). */
        const vector<uint16>& getLaneCounts() const { return _listLaneCount; }

        /** @brief 트랙 왼쪽에서 @p pivotX 픽셀인 점을 중심으로 @p factor 배 확대합니다(1 보다 작으면 확대). */
        void zoom( float32 pivotX, float32 trackWidth, float32 factor );
        /** @brief @p deltaPixels 만큼 보이는 범위를 옮깁니다. */
        void pan( float32 deltaPixels, float32 trackWidth );

        // ------------------------------------------------------------------------------
        // 3) 트레이스 저장 · 불러오기 · 검색
        // ------------------------------------------------------------------------------
        /** @brief 엔진 프로파일러의 최근 프레임을 `Traces` 에 씁니다. 결과를 로그에 남깁니다. */
        void saveTrace() const;
        /** @brief 지정한 파일을 불러옵니다. 성공하면 true 이며, 결과 한 줄은 `getTraceStatus` 에 남습니다. */
        [[nodiscard]] bool loadTraceFile( const AbsolutePath& path );
        /** @brief 저장 폴더의 가장 최근 트레이스를 불러옵니다. 성공하면 true 입니다. */
        [[nodiscard]] bool loadLatestTrace();
        /** @brief 불러온 트레이스를 내립니다. */
        void unloadTrace();
        bool hasLoadedTrace() const { return _bLoadedTrace == SW_TRUE; }
        /** @brief 불러온 트레이스의 스레드 수입니다. 없으면 0 입니다. */
        uint32        getLoadedTraceThreadCount() const { return _bLoadedTrace == SW_TRUE ? static_cast<uint32>( _loadedTrace._listThread.size() ) : 0; }
        const string& getTraceStatus() const { return _traceStatus; }
        /** @brief 구간 이름 검색란의 글입니다(검색란이 직접 고친다). */
        fixed_string<constant::buffer::kMax128>& editTraceSearch() { return _traceSearch; }
        /** @brief 마지막 `layout` 의 사각형 가운데 검색어와 맞은 수입니다(화면 밖 스레드 행도 센다). */
        uint32 getTraceSearchMatchCount() const { return _traceSearchMatched; }
        /** @brief 다음 그리기에서 Timeline 탭을 고르게 합니다. */
        void requestTimelineTab() { _bSelectTimelineTab = SW_TRUE; }
        /** @brief Timeline 탭을 골라야 하면 true 를 한 번 반환합니다. */
        bool takeTimelineTabRequest();

        // ------------------------------------------------------------------------------
        // 4) 호출 트리
        // ------------------------------------------------------------------------------
        bool                                isCallTreeFrozen() const { return _bCallTreeFrozen == SW_TRUE; }
        void                                setCallTreeFrozen( bool bFrozen ) { _bCallTreeFrozen = bFrozen ? SW_TRUE : SW_FALSE; }
        const ProfilerCallTreeVisibleRange& getCallTree() const { return _callTree; }

    private:
        /** @brief 에디터의 엔진 프레임 프로파일러입니다(필수 서비스 — 없으면 멈춘다). Model 안에서만 쓴다. */
        static FrameProfilerSubsystem& getFrameProfiler();
        /** @brief 불러온 트레이스를 살아 있는 기록 아래에 겹쳐 그릴 목록으로 만듭니다. 첫 시각을 맞춰 겹칩니다. @p bLiveChanged 가 거짓이고 맞춘 시각이 같으면 지난 목록을 그대로 둡니다. */
        void composeDraw( bool bLiveChanged );
        /** @brief 그릴 목록을 살아 있는 기록과 @p shift 만큼 옮긴 불러온 트레이스로 다시 짓습니다. */
        void rebuildDraw( int64 shift );
        /** @brief 확대하지 않았으면 보이는 범위를 수집 구간에 맞춥니다. */
        void followWindow();
        /** @brief 타임라인 녹화를 새로 시작합니다. 지난 사건을 비우고 보이는 범위를 수집 구간에 맞춥니다. 계측 켜기는 부르는 쪽(수집 모델)이 합니다. */
        void beginTimelineRecording( ProfilerTimeline& timeline );
        /** @brief 최근 프레임 사건을 모으고(Freeze 가 아니면), 불러온 트레이스를 겹치고, 보이는 범위의 프레임 경계를 모읍니다. 그리기 전에 부릅니다. */
        void collect( const ProfilerTimeline& timeline );
        /** @brief 불러온 트레이스의 구간 이름 표입니다. 없으면 nullptr 이며, `kLoadedSlotBase` 이상인 슬롯이 이 표를 가리킵니다. */
        const vector<string>* getLoadedSlotNames() const;
        /**
         * @brief 녹화를 켜거나 끕니다. 켤 때 @p view 의 지난 기록을 비우고 수집도 켭니다 — 녹화는 계측이 켜져 있어야 쌓인다(스코프가 시계를 읽어야 한다).
         * @details 끌 때 수집은 그대로 둔다 — 수집은 다른 탭도 쓴다.
         */
        FUNCTION( TestCallable )
        void toggleRecordingWith( FrameProfilerSubsystem& profiler, ProfilerCaptureViewModel& inoutCapture, ProfilerRecordingView view );
        /** @brief 호출 트리 녹화를 새로 시작합니다. 지난 사건과 합친 트리를 비웁니다. */
        FUNCTION( TestCallable )
        void beginCallTreeRecording( ProfilerTimeline& timeline );
        /**
         * @brief 끝난 마지막 프레임을 호출 트리에 더하고, 정렬 주기가 되었으면 순서를 다시 짓습니다. Freeze 면 프레임 수만 맞춥니다.
         * @param now 지금 시각. 정렬 주기를 잰다.
         */
        FUNCTION( TestCallable )
        void updateCallTreeFrom( const ProfilerTimeline& timeline, MonotonicNanoseconds now );

    private:
        const FrameProfilerSubsystem*           _pNameSource;    ///< 구간 이름을 찾을 프로파일러(`collect()` · `updateCallTree()` 가 프레임마다 건다, 그 전에는 nullptr)
        vector<ProfilerTimelineThread>          _listThread;     ///< 최근 프레임 사건(Freeze 면 그대로 둔다)
        vector<ProfilerTimelineRect>            _listRect;       ///< 배치 결과(프레임마다 다시 채운다)
        vector<uint16>                          _listLaneCount;  ///< 스레드마다 겹친 레인 수
        vector<uint64>                          _listFrameBegin; ///< 보이는 범위의 프레임 경계
        uint64                                  _windowBegin;    ///< 수집한 구간(최근 N 프레임)
        uint64                                  _windowEnd;
        uint64                                  _viewBegin; ///< 보이는 범위(확대와 이동의 결과)
        uint64                                  _viewEnd;
        uint32                                  _frameCount;             ///< 최근 프레임 수(1 · 4 · 16)
        ProfilerCallTreeVisibleRange            _callTree;               ///< 최근 N 프레임의 호출 트리(새 프레임만 더하고 빠진 프레임은 뺀다, Freeze 면 그대로)
        vector<ProfilerTimelineThread>          _listCallFrame;          ///< 호출 트리에 더할 한 프레임의 사건(다시 쓰는 버퍼)
        vector<uint64>                          _listCallFrameBegin;     ///< 호출 트리에 아직 더하지 않은 프레임 시작 시각(다시 쓰는 버퍼)
        uint64                                  _callTreeFrameEnd;       ///< 호출 트리에 마지막으로 더한 프레임의 끝(같으면 새 프레임이 없다)
        MonotonicNanoseconds                    _callTreeOrderTime;      ///< 호출 트리의 정렬을 마지막으로 다시 지은 시각(`min()` 이면 아직 없다)
        uint8                                   _bTimelineFrozen    : 1; ///< Freeze 상태다. 녹화는 계속하고 화면만 멈춘다
        uint8                                   _bTimelineZoomed    : 1; ///< 사용자가 확대하거나 이동했다. 아니면 보이는 범위가 수집한 구간을 따라간다
        uint8                                   _bCallTreeFrozen    : 1; ///< 호출 트리를 다시 합치지 않는다
        uint8                                   _bLoadedTrace       : 1;
        uint8                                   _bSelectTimelineTab : 1; ///< 다음 그리기에서 Timeline 탭을 고른다(`ProfilerPanel::openTraceInTimeline`)
        uint8                                   _bDrawStale         : 1; ///< 불러온 트레이스가 바뀌어 `_listDraw` 를 다시 지어야 한다
        ProfilerLoadedTrace                     _loadedTrace;            ///< 불러온 트레이스. `_bLoadedTrace` 일 때만 의미가 있다
        vector<ProfilerTimelineThread>          _listDraw;               ///< 그릴 스레드(살아 있는 것과 불러온 것). 살아 있는 기록 · 맞춘 시각이 바뀔 때만 다시 짓는다
        vector<uint64>                          _listLoadedFrameDraw;    ///< 불러온 트레이스의 프레임 경계(살아 있는 기록의 시각으로 변환한 것)
        string                                  _traceStatus;            ///< 마지막 불러오기 결과 한 줄
        fixed_string<constant::buffer::kMax128> _traceSearch;
        int64                                   _drawShift; ///< `_listDraw` 를 지을 때 불러온 트레이스를 옮긴 나노초
        uint32                                  _traceSearchMatched;
    };
} // namespace sw::editor
