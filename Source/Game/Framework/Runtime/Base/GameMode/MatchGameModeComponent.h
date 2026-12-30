/**
 * @file MatchGameModeComponent.h
 * @brief 이기고 지는 한 판을 돌리고 미니게임을 스스로 끝내는 디렉터의 베이스입니다.
 * @details 언리얼 `AGameMode` 의 매치 상태(`EndMatch`)에 해당한다 — 끝이 없는 판(마을 · 도시 · 공원)의 디렉터는 `GameModeComponent` 에서 바로 나온다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchResult.h"
#include "Game/Framework/Runtime/Base/Minigame/IMinigameResultSource.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class MatchGameModeComponent
     * @brief 판의 끝 흐름(결과 → 결과를 보이는 시간 → 미니게임 끝내기)을 쥔 디렉터입니다.
     * @details 파생은 걸음(`updateMatch`)과 끝을 알리는 한 줄(`finishMatch`)만 적는다. 끝난 판에서는 걸음이 불리지 않고, 결과를 보이는 시간이 다 되면 베이스가 미니게임을 한 번 끝낸다.
     *          끝내기(`finishMinigame`)는 이 클래스 안에만 있다 — 파생이 유지 시간을 건너뛰거나 두 번 끝낼 수 없다.
     */
    REFLECT( Abstract, Category = "Framework", DisplayName = "Match Game Mode", Tooltip = "Base of the game modes whose match ends with a result and finishes the minigame" )
    class SW_GAME_API MatchGameModeComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        static constexpr const utf8* kWinResult  = "win";
        static constexpr const utf8* kLoseResult = "lose";
        static constexpr const utf8* kDrawResult = "draw";
        static constexpr const utf8* kFledResult = "fled";

        explicit MatchGameModeComponent( GameObject& owner );
        ~MatchGameModeComponent() override;

        /** @brief 판이 끝났으면(`finishMatch`) true 입니다. 다시 연 판(`resetAndStartGame`)은 false 입니다. */
        bool isMatchEnded() const { return _matchResult != MatchResult::Ongoing; }
        /** @brief 도는 판만 입력을 받습니다(끝난 판은 걸음이 돌지 않아 명령을 쓸 곳이 없다). 남의 차례 · 연출 중을 더 가르는 디렉터만 덮는다. */
        bool isAcceptingInput() const override { return isMatchInProgress(); }
        /**
         * @brief 판의 결과입니다. 도는 판이면 `Ongoing` 입니다. 키트는 결과를 따로 들지 않고 이것을 읽는다(HUD · 감시 값).
         * @details 감시 값은 키트마다 두지 않고 여기 하나다 — 씬에서 오브젝트 번호가 가장 작은 판 디렉터를 고른다(`ReflectedDevEntrySubsystem`, 미니게임 씬에 판을 끝내는 디렉터는 하나다).
         */
        FUNCTION( Watch = "Match.Result", Tooltip = "MatchResult name of the active match director (Ongoing until finishMatch)" )
        MatchResult getMatchResult() const { return _matchResult; }
        /**
         * @brief 결과에 실을 값을 모읍니다(`IMinigameResultSource` 포트의 몸체). 이긴 판이면 결과 값 `money`(`_winReward`)를 먼저 내고, 파생이 더 내는 값(`collectExtraResult`)을 잇습니다.
         * @details 승리 보상을 베이스가 먼저 내므로 파생이 베이스를 먼저 부르는 약속을 지키지 않아도 보상이 빠지지 않는다.
         */
        void collectMinigameResult( vector<MinigameResultValue>& outListValue ) const;

    protected:
        /** @brief 결과를 보이지 않고 바로 끝내는 디렉터면 @p resultHoldSeconds 를 0 으로 엽니다. */
        explicit MatchGameModeComponent( GameObject& owner, Duration resultHoldSeconds );

        /** @brief 씨앗을 바꿉니다. 기본 씨앗이 다른 키트의 생성자(씬이 적으면 그 값이 덮는다)와 씨앗을 바꾸는 개발 명령이 부른다. 연 판은 다음에 열 때 새 씨앗을 쓴다. */
        FUNCTION( TestCallable )
        void setSeed( uint32 seed ) { _seed = seed; }

        /** @brief 승리 보상 `money` 밖에 결과에 더 실을 값(번 돈 · 얻은 물건 · 점수)을 @p outListValue 에 더합니다. 기본은 없음입니다. 한 판 임시 상태를 쥔 디렉터가 덮는다. */
        virtual void collectExtraResult( vector<MinigameResultValue>& /*outListValue*/ ) const {}

        /**
         * @brief 자동 플레이 여부를 판 객체의 "누가 모는가" 에 적는 자리입니다. 도는 판의 걸음(`updateMatch`) 앞마다 지금 값을 받는다.
         * @details 판 객체가 조종 주체(사람 · AI)를 들고 있는 디렉터만 덮는다. 판을 열 때 넘긴 값만 쓰면 실행 중에 바꾼 자동 플레이가 닿지 않는다.
         */
        virtual void applyAutoPlay( bool /*bAutoPlay*/ ) {}
        /** @brief 도는 판의 걸음입니다. 시간이 흐른 프레임에만(@p deltaTime 0 초과), 판이 끝날 때까지 불립니다(`updateGame` 계약). */
        virtual void updateMatch( GameSeconds frameTime ) = 0;
        /**
         * @brief 디렉터 계약 ③ — 판을 결과 @p result 로 끝냅니다(`Ongoing` 은 받지 않는다). `_resultHold` 뒤 미니게임을 결과 이름(`findResultName`)으로 끝내며, 0 이면 지금 끝낸다.
         * @details 판마다 한 번이다. 이기면 `_wonSound`, 그 밖(지기 · 비기기 · 도망)은 `_lostSound` 를 쌓는다. 넘길 값은 미니게임을 끝낼 때 `collectMinigameResult` 가 모은다.
         *          결과는 열거 하나다 — 키트가 Phase 열거에 Victory/Defeat 를 섞거나 승패 불 둘을 들지 않는다(언리얼 `AGameModeBase::HasMatchEnded` 처럼 베이스가 쥔다).
         */
        void finishMatch( MatchResult result );

        /** @brief 도는 판이면 `updateMatch` 를, 끝난 판이면 결과를 보이는 시간을 흘립니다. */
        void updateGame( GameSeconds frameTime ) override;
        /** @brief 판이 열렸고 아직 끝나지 않았으면 true 입니다. 키트 Phase 에는 끝 단계가 없어 명령 입구는 이것으로 끝난 판을 거절한다. */
        FUNCTION( TestCallable )
        bool isMatchInProgress() const { return isStarted() && isMatchEnded() == false; }
        /** @brief 이 판의 난수 씨앗(씬 칸 `_seed`)입니다. 규칙 객체는 씨앗을 인자로 받고, 키트는 씨앗 칸을 따로 두지 않는다. 같은 씨앗은 같은 판을 다시 연다. */
        uint32 getSeed() const { return _seed; }
        /** @brief @p result 의 미니게임 결과 이름(`kWinResult` 등)입니다. 보상 표가 이 이름으로 찾는다. `Ongoing` 은 빈 이름입니다. */
        static const utf8* findResultName( MatchResult result );
        /**
         * @brief 사람의 명령을 기다리는 중이면 true 입니다 — 도는 판이고 자동 플레이가 아니다.
         * @details 자동 플레이가 사람의 입력을 대신 내는 디렉터는 명령 입구와 `isAcceptingInput` 재정의에서 이것을 쓴다(키트마다 같은 세 조건을 다시 적지 않는다).
         */
        FUNCTION( TestCallable )
        bool isAwaitingPlayerCommand() const { return isMatchInProgress() && isAutoPlayOn() == false; }
        /** @brief 끝난 판의 이긴 팀 @p winningTeam 을 @p localTeam 쪽 결과로 옮깁니다. 이긴 팀이 없으면 `Draw` 입니다. */
        FUNCTION( TestCallable )
        static MatchResult computeTeamResult( const optional<int32> winningTeam, int32 localTeam );

    private:
        /**
         * @brief 이 디렉터가 도는 미니게임을 `_matchResult` 의 이름(`findResultName`)으로 끝냅니다. 켜진 미니게임이 없거나 이 디렉터가 맨 위 미니게임의 것이 아니면 오류를 남기고 끝내지 않는다(허브 판에서 부르면 계약 위반이다).
         * @details 나가기는 다음 게임 인스턴스 갱신(틱 밖)이 한다(`MinigameSubsystem::requestLeave`) — 하위 레벨 나가기가 이 디렉터를 지우므로 규칙 안에서 바로 나가지 않는다.
         */
        void finishMinigame();

    private:
        PROPERTY( Category = "Match", DisplayName = "Result Hold", Tooltip = "Seconds the result stays on screen before the minigame finishes", Min = 0.0, Units = s )
        Duration _resultHold;
        PROPERTY( Category = "Match", DisplayName = "Seed", Tooltip = "Seed of this match's random rolls (not 0); the same seed replays the same match", Min = 1 )
        uint32 _seed{ DeterministicRandom32::kDefaultSeed };
        PROPERTY( Category = "Match", DisplayName = "Win Reward", Tooltip = "Result value 'money' reported on victory (0 reports nothing)", Min = 0 )
        int32 _winReward{ 0 };
        // 판 끝 소리를 내지 않는 디렉터(전략 · 리듬 · 슈터)가 있어 Required 가 아니다. 빈 값은 데이터가 정한 소리 없음이다(`GameSoundQueue::queueEvent` 계약).
        PROPERTY( Category = "Sound", DisplayName = "Won Sound", Tooltip = "Sound event when the match ends in a win (empty is silent)" )
        hashed_string _wonSound{};
        PROPERTY( Category = "Sound", DisplayName = "Lost Sound", Tooltip = "Sound event when the match ends in a loss, a draw or a flight (empty is silent)" )
        hashed_string _lostSound{};

        PROPERTY( RuntimeState )
        MatchResult _matchResult{ MatchResult::Ongoing }; ///< 판의 결과(도는 판은 `Ongoing`)
        PROPERTY( RuntimeState )
        Countdown _resultHoldLeft{}; ///< 끝난 뒤 미니게임을 끝내기까지 남은 시간(다 된 걸음에 한 번 끝낸다)

        PROPERTY( Interface = IMinigameResultSource )
        MinigameResultPort<MatchGameModeComponent> _minigameResultPort{ *this };
    };
} // namespace sw
