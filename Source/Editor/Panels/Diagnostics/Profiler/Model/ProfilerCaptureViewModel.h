/**
 * @file ProfilerCaptureViewModel.h
 * @brief 프로파일러 패널 구간 탭(CPU · GPU · Counters)의 수집 상태와 명령입니다 — 수집 켜기, 정지 · 재개, 스파이크에서 멈춤, 캡처 저장 · 불러오기, 프레임 고르기(ImGui 없음).
 * @details 그리기는 `ProfilerPanel` 이 하고, 단추는 이 클래스의 명령만 부른다. 유니티 Profiler 의 Record 끄기 · 프레임 선택, 언리얼 stat hitches · Save/Load 에 해당한다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Time/Duration.h"
#include "Core/Time/IClock.h"

#include "Editor/Panels/Diagnostics/Profiler/Model/ProfilerScopeHistory.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerEnableRequest.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /**
     * @class ProfilerCaptureViewModel
     * @brief 최근 N 프레임의 구간 기록(`ProfilerScopeHistory`)과 그것을 다루는 명령을 가집니다.
     */
    REFLECT( DevReflect )
    class ProfilerCaptureViewModel
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 기록하는 동안 테이블 통계를 다시 짓는 간격입니다(4 Hz — 언리얼 stat · 유니티 Profiler 처럼 수치 표는 프레임보다 느리게 갱신한다). */
        static constexpr Duration kRowRefreshInterval = Duration::fromMilliseconds( 250 );

        /** @brief 수집을 켠 채(멈추지 않고) 시작합니다. 갱신 간격은 실제 단조 시계로 잽니다. */
        ProfilerCaptureViewModel();
        /** @brief 갱신 간격을 @p clock 으로 잽니다(테스트는 `ManualClock` 을 민다). 시계는 빌려 쓰므로 이 객체보다 오래 살아야 합니다. */
        explicit ProfilerCaptureViewModel( ClockReference clock );

        /** @brief 에디터의 엔진 프로파일러로 `update` 합니다. View 가 부르는 판이다 — 서비스는 Model 안에서만 찾는다(MVVM 계약). */
        void update() { updateFrom( getFrameProfiler() ); }

        /** @brief 수집을 켜거나 끕니다. 끄면 이 창이 건 켜 둘 요청만 놓아서 다른 도구가 켠 계측은 남는다. */
        void setCollect( FrameProfilerSubsystem& profiler, bool bCollect );
        /** @brief 에디터의 엔진 프로파일러로 `setCollect` 합니다(View 가 부르는 판). */
        void setCollect( bool bCollect ) { setCollect( getFrameProfiler(), bCollect ); }
        /** @brief 에디터의 엔진 프로파일러에 건 요청을 놓습니다(View 가 부르는 판). */
        void releaseProfiler() { releaseProfilerWith( getFrameProfiler() ); }
        /** @brief 수집이 켜져 있으면 true 입니다. */
        bool isCollecting() const { return _bCollect == SW_TRUE; }
        /** @brief 기록을 비우고 가장 최근 프레임을 고릅니다. */
        void clear();
        /** @brief 수집을 멈춥니다. 보던 프레임은 그대로입니다. */
        void pause() { _bCapturePaused = SW_TRUE; }
        /** @brief 수집을 다시 시작하고 가장 최근 프레임을 고릅니다. */
        void resume();
        /** @brief 수집을 멈췄으면 true 입니다. 스파이크를 잡았거나 캡처 파일을 열었을 때 멈춥니다. */
        bool isPaused() const { return _bCapturePaused == SW_TRUE; }

        /** @brief GT.Frame 이 임계값을 넘으면 멈출지 정합니다. */
        void setPauseOnSpike( bool bPauseOnSpike ) { _bPauseOnSpike = bPauseOnSpike ? SW_TRUE : SW_FALSE; }
        bool isPauseOnSpike() const { return _bPauseOnSpike == SW_TRUE; }
        /** @brief 스파이크 임계값(GT.Frame, ms)입니다. 입력란이 직접 고칩니다. */
        float32& editSpikeThresholdMs() { return _spikeThresholdMs; }

        /** @brief 캡처를 `getCaptureFilePath` 에 씁니다. 결과를 로그에 남기고 성공하면 true 입니다. */
        bool saveCapture() const;
        /** @brief 캡처 파일을 읽습니다. 성공하면 새 프레임이 덮어쓰지 않게 수집을 멈추고 true 입니다. */
        bool loadCapture();

        /** @brief 테이블의 "Last" 열이 보여 줄 프레임입니다. 0 이 가장 최근입니다. */
        uint32 getSelectedFrameOffset() const { return _rowQuery._frameOffset; }
        /** @brief 그래프에서 고른 프레임을 정합니다. */
        void selectFrameOffset( uint32 frameOffset ) { _rowQuery._frameOffset = frameOffset; }
        /** @brief 테이블 정렬을 정합니다(헤더를 누른 결과). @p pSortValue 가 널이면 이름 열이다. */
        void setSort( float64 ProfilerScopeRow::* pSortValue, SortOrder order );
        /**
         * @brief 종류 @p type 와 검색어 @p filterText 의 테이블 행입니다. 질의(종류 · 검색어 · 정렬 · 고른 프레임)가 바뀌면 바로, 기록 중 새 프레임만 담겼으면 `kRowRefreshInterval` 마다 다시 짓는다.
         * @details 행마다 창 전체 값을 정렬해 백분위를 구하므로 프레임마다 다시 짓지 않는다. 멈춘 동안은 담은 프레임과 다르면 바로 짓는다(멈춘 프레임의 값을 보인다).
         */
        const vector<ProfilerScopeRow>& syncRows( ProfilerScopeType type, string_view filterText );

        /** @brief 구간 기록입니다(그래프 값 · 창 크기 · 프레임 수를 읽는다). */
        const ProfilerScopeHistory& getHistory() const { return _scopeHistory; }

    private:
        /** @brief 에디터의 엔진 프레임 프로파일러입니다(필수 서비스 — 없으면 멈춘다). Model 안에서만 쓴다. */
        static FrameProfilerSubsystem& getFrameProfiler();
        /** @brief 새로 수집한 프레임의 GT.Frame 이 임계값을 넘었으면 수집을 멈추고 플레이를 일시정지합니다(Pause on spike). */
        void pauseOnSpike();
        /** @brief 패널이 열려 있는 프레임마다 부릅니다. 수집이 켜져 있으면 엔진 프로파일러에 켜 둘 요청을 걸고, 멈추지 않았으면 한 칸 담은 뒤 스파이크를 봅니다. */
        FUNCTION( TestCallable )
        void updateFrom( FrameProfilerSubsystem& profiler );
        /** @brief 건 켜 둘 요청을 놓습니다(창을 닫을 때). 수집 설정은 그대로라 다시 열면 `update` 가 다시 건다. */
        FUNCTION( TestCallable )
        void releaseProfilerWith( FrameProfilerSubsystem& profiler );

    private:
        ProfilerScopeHistory       _scopeHistory;              ///< 최근 N 프레임을 담는 링 버퍼
        ProfilerRowQuery           _rowQuery;                  ///< 검색어 · 정렬 · 고른 프레임(종류는 탭이 정한다)
        ProfilerRowQuery           _builtQuery;                ///< `_listRow` 를 지은 질의
        vector<ProfilerScopeRow>   _listRow;                   ///< 지은 테이블 행(`syncRows`)
        uint64                     _builtFrameCount{ 0 };      ///< `_listRow` 를 지을 때 담겨 있던 프레임 수
        ClockReference             _clock;                     ///< 갱신 간격을 재는 시계
        MonotonicNanoseconds       _builtTime;                 ///< `_listRow` 를 지은 시각(`_clock`)
        FrameProfilerEnableRequest _enableRequest;             ///< 엔진 프로파일러에 건 켜 둘 요청
        float32                    _spikeThresholdMs{ 33.3f }; ///< Pause on spike 임계값(GT.Frame, ms)
        uint8                      _bCollect       : 1;        ///< 엔진 프로파일러를 켜 두고 수집한다
        uint8                      _bPauseOnSpike  : 1;        ///< GT.Frame 이 임계값을 넘으면 멈춘다
        uint8                      _bCapturePaused : 1;        ///< 수집을 멈췄다
        uint8                      _bRowsStale     : 1;        ///< 기록을 비우거나 캡처를 읽어 `_listRow` 를 다시 지어야 한다
    };
} // namespace sw::editor
