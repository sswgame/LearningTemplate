/**
 * @file ReplayBar.h
 * @brief 리플레이 재생 막대입니다. 재생 틱을 슬라이더로 보이고 끌어 탐색하며, 1 초 되감기 · 일시정지 · 배속 · 자유 시점 · 기록 파일 불러오기 · 닫기 버튼을 받습니다.
 * @details 화면 문서(`Content/engine/resource/ui/screens/replay_bar.ui.xml` 모양)를 UI 시스템으로 열고 리플레이 세션(`ReplaySubsystem`)을 부린다. 막대는 세계를 돌리지 않는다.
 *          세션이 프레임마다 재생기를 돌리고(`ReplaySubsystem::update`), 막대는 세션의 재생 상태를 위젯에 맞추고 버튼을 세션 호출로 바꾼다.
 *          여닫기는 `ReplayBarHostSubsystem` 이 재생 수명에 맞춰 한다.
 *          - 배속: 렌더 프레임 하나에 돌 기록 틱 수(1 → 2 → 4 → 8 → 1). 시간 배율을 쓰지 않는다(`ReplayPlayer` 의 배속 규칙). 일시정지는 0 틱이다.
 *          - 불러오기: 문서의 글 입력 `FilePath` 에 적은 절대 경로의 `.swreplay` 를 읽어(`ReplaySubsystem::readFile`) 튼다.
 *          막대 문서의 이름(`Scrub` · `TimeText` · `PlayPauseLabel` · `SpeedLabel` · `FilePath`)과 명령(`Replay.<명령 함수 이름>` — `Replay.StepBack` ·
 *          `Replay.TogglePause` · `Replay.CycleSpeed` · `Replay.ToggleFreeCamera` · `Replay.LoadFromPath` · `Replay.Dismiss`)이 계약이다. 이름이 없으면 열기가 오류로 멈춘다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/UI/Screen/UIOwnedScreen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ReplaySubsystem;
    class UISubsystem;
    class Widget;

    /**
     * @class ReplayBar
     * @brief 화면 하나와 리플레이 세션을 잇는 막대입니다. 세션과 UI 시스템은 막대보다 오래 살아야 합니다. 게임 스레드에서만 씁니다.
     */
    REFLECT()
    class SW_GAME_API ReplayBar
    {
    public:
        REFLECT_BODY();

        /** @brief 배속 단계의 상한(렌더 프레임당 기록 틱 수)입니다. */
        static constexpr uint32 kMaxTicksPerFrame = 8;

        ReplayBar();
        ~ReplayBar();
        ReplayBar( const ReplayBar& )            = delete;
        ReplayBar& operator=( const ReplayBar& ) = delete;

        /**
         * @brief 문서 @p documentPath 로 막대를 엽니다. 이미 열려 있으면 먼저 닫습니다. 세션이 틀고 있지 않아도 열린다(불러오기로 튼다).
         * @return 문서를 열지 못했거나 필요한 위젯이 없으면 false 이고 오류를 남깁니다(막대는 닫힌 채).
         */
        [[nodiscard]] bool open( UISubsystem& ui, string_view documentPath, ReplaySubsystem& replay );
        /** @brief 막대를 닫습니다. 재생은 멈추지 않고 배속도 그대로이며, 막대로 건 일시정지만 풉니다. 열려 있지 않으면 아무 일도 없습니다. */
        void close();
        /** @brief 프레임마다 부릅니다. 슬라이더 범위와 값 · 시각 글 · 배속 글을 재생에 맞춥니다. 사용자가 화면을 닫았으면(뒤로 가기) 막대도 닫힌 것으로 칩니다. */
        void update();

        bool   isOpen() const { return _bOpen != SW_FALSE; }
        bool   isPaused() const { return _bPaused != SW_FALSE; }
        uint32 getTicksPerFrame() const { return _ticksPerFrame; }

        // 막대 문서의 단추가 내는 화면 명령이다. 명령 하나는 함수 하나이고 문서의 `_command` 글은 `Replay.` 뒤에 함수 이름을 붙인 것이다(`UIScreen::runCommand`).
        // 명령을 더하면 여기 함수 하나를 더한다 — `open` 이 이 형식의 반사 함수마다 명령을 받는다.
        FUNCTION( Category = "Replay Command", Tooltip = "Seek one second back" )
        void stepBack();
        FUNCTION( Category = "Replay Command", Tooltip = "Pause or resume the playback" )
        void togglePause();
        FUNCTION( Category = "Replay Command", Tooltip = "Pick the next playback speed (1, 2, 4, 8 ticks per frame, then 1)" )
        void cycleSpeed();
        FUNCTION( Category = "Replay Command", Tooltip = "Switch between the recorded view and the free camera" )
        void toggleFreeCamera();
        /** @brief 글 입력 `FilePath` 의 경로를 읽어 틉니다. 못 하면 까닭을 경고로 남깁니다. */
        FUNCTION( Category = "Replay Command", Tooltip = "Play the replay file at the path typed into FilePath" )
        void loadFromPath();
        /** @brief 닫기 단추입니다. 명령을 처리하는 중이라 `close` 와 달리 명령 등록은 지우지 않습니다(화면 닫기는 지연 처리이고, 닫는 중인 화면은 명령을 내지 않는다). */
        FUNCTION( Category = "Replay Command", Tooltip = "Close the bar" )
        void dismiss() { markClosed(); }

    private:
        friend struct ReplayBarTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 화면의 위젯이 낸 명령 `Replay.<이름>` 을 받아 그 이름의 명령 함수를 부릅니다. */
        void onCommand( const hashed_string& command, Widget& source );
        /** @brief 사용자가 슬라이더를 끌어 바꾼 값을 탐색 목표로 삼습니다(`update` 가 맞춘 값은 건너뛴다). */
        void onScrub( float32 value );
        /** @brief 일시정지 · 배속을 세션에 넣습니다. 틀고 있지 않으면 할 일이 없습니다. */
        void applySpeed();
        void updateLabels();
        /** @brief 막대를 닫힌 상태로 둡니다(닫기 단추 · 뒤로 가기 · `close` 가 함께 쓴다). 막대로 건 일시정지를 풉니다. */
        void markClosed();
        /** @brief 배속 버튼이 고를 다음 단계입니다. 2 의 거듭제곱으로 올라가고 상한을 넘으면 1 로 돌아갑니다(0 · 단계 사이 값은 그 위 단계). */
        static uint32 findNextTicksPerFrame( uint32 ticksPerFrame );

    private:
        ReplaySubsystem*     _pReplay;
        Subscription         _scrubSubscription;       ///< 슬라이더 값 변경 구독. 화면이 먼저 닫혀 슬라이더가 사라지면 무효가 된다
        vector<Subscription> _listCommandRegistration; ///< 화면 명령 등록 구독(명령 함수마다 하나). 화면이 먼저 닫히면 무효가 된다
        float32              _shownMin;
        float32              _shownMax;
        uint32               _ticksPerFrame;
        UIOwnedScreen        _screen;
        uint8                _bOpen;
        uint8                _bPaused;
        uint8                _bSyncing; ///< `update` 가 슬라이더 값을 쓰는 동안 참. 그 알림을 사용자 입력으로 보지 않는다
    };
} // namespace sw
