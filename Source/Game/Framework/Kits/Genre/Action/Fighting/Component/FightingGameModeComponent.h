/**
 * @file FightingGameModeComponent.h
 * @brief 3D 격투 키트(`Game_Fighting`)의 디렉터 — 대전 한 판을 진행합니다. 키트의 대전(`FightingMatch`)을 플레이어 입력 명령(`submitPlayerInput`)과 컴퓨터 상대로 60 Hz 걸음마다 돌립니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트, 엔진 시계 · 렌더를 모른다)을 들고 씬과 잇는다. 입력 · 모습 · HUD 는 클라이언트 모듈
 *          (`Game_Client_Fighting` 의 `FightingViewComponent`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다.
 *          캐릭터 수치는 카탈로그(`FighterCatalog`), 대전 규칙 · 컴퓨터 상대의 손놀림은 씬 데이터다. 대전이 끝나면 `_resultHold` 뒤 미니게임을 끝낸다(디렉터 계약 ③) —
 *          이기면 결과 값 `money`(`_winReward`)를 내보낸다. 자동 플레이면 플레이어 쪽도 컴퓨터가 쥔다.
 *          장르 완결 루프 시나리오: `dev/game/automation/fighting/fighting_slice.scenario.xml`.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/FighterCatalog.h"
#include "Game/Framework/Kits/Genre/Action/Fighting/FightingMatch.h"
#include "Game/Framework/Kits/Genre/Action/Fighting/FightingMatchSetup.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchResult.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AbsolutePosition;

    /** @brief 컴퓨터가 쥔 쪽의 손놀림입니다. 생각할 때 고른 방향을 다음 생각까지 쥔다. 디렉터의 상태 칸(`FightingGameModeComponent::_arrAIState`) 원소로 실린다. */
    REFLECT()
    struct FightingAIState
    {
        REFLECT_BODY();

        PROPERTY( Min = 0 )
        int32 _thinkFramesLeft{ 0 };
        PROPERTY( Min = 0, Max = 9 )
        uint8 _direction{ 0 }; ///< 넘패드 방향 1..9. 0 이면 아직 고르지 않았다(중립)
    };

    /**
     * @class FightingGameModeComponent
     * @brief 라운드 → 대전 끝 → 결과를 플레이어 입력 명령과 컴퓨터 상대로 진행합니다. 0 번이 플레이어, 1 번이 상대입니다.
     */
    REFLECT( Category = "Fighting", DisplayName = "Fighting Game Mode", Tooltip = "Runs one Fighting kit match: player 0 from input commands (or the computer on auto play), player 1 by the computer" )
    class SW_KIT_API FightingGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kPlayer   = 0;
        static constexpr int32 kOpponent = 1;

        explicit FightingGameModeComponent( GameObject& owner );
        ~FightingGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /**
         * @brief 이번 프레임의 플레이어 입력을 넘깁니다. 방향(넘패드 1..9, 화면 기준)은 마지막 값으로 덮고, 버튼 누름(카탈로그 `buttons` 순서의 비트)은 다음 걸음이 쓸 때까지 모읍니다.
         * @return 판이 열렸고 대전이 끝나지 않아 입력을 받으면 true 입니다(`isAcceptingInput`). 방향이 1..9 밖이면 받지 않고 false 입니다.
         */
        [[nodiscard]] bool submitPlayerInput( uint8 direction, uint16 pressedButtons );
        /**
         * @brief 무대 투표 · 밴픽 · 스타일 고르기에서 이 사람이 @p choice 를 금지하거나 고릅니다(지금 차례의 뜻을 따른다).
         * @return 밴픽이 아니거나 차례가 아니거나 고를 수 없으면 false 입니다. 밴픽 중에는 `submitPlayerInput` 이 받지 않는다.
         */
        [[nodiscard]] virtual bool submitPlayerDraft( const hashed_string& choice );
        /**
         * @brief 훈련을 켜거나 끄고, 고른 무대 · 캐릭터로 대전을 새로 엽니다(클라이언트의 훈련 액션).
         * @details 훈련 대전은 시간이 흐르지 않고 피해로 쓰러지지 않으며 콤보가 끝나면 체력이 차고(`FightingRules::_bTraining`), 상대는 컴퓨터 대신 가만히 섭니다(`fighting.dummy` 로 바꾼다).
         * @return 대전 중이 아니거나 밴픽 중이거나 넷 대전(두 프로세스의 규칙이 같아야 한다)이면 받지 않고 false 입니다.
         */
        [[nodiscard]] bool setTraining( bool bTraining );

        // ---- 개발 명령(시나리오 · 연습) ----
        /** @brief 상대를 @p opponentX(무대 밖이면 벽 앞)에, 플레이어를 그 왼쪽 @p distance 에 세웁니다. 대전 중이 아니면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "fighting.place", Tooltip = "Put the opponent at x (clamped to the wall) and the player this far to its left" )
        bool placeFighters( float32 distance, float32 opponentX );
        /** @brief @p player 의 체력을 정합니다. 0 이면 다음 걸음에 K.O. 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "fighting.health", Tooltip = "Set the health of a fighter (0 player, 1 opponent)" )
        bool setHealth( int32 player, int32 health );
        /**
         * @brief 상대의 손을 컴퓨터 대신 쥡니다. 넘패드 @p direction 을 계속 쥐고 @p buttons(비트)를 다음 걸음에 한 번 누릅니다. 방향 0 이면 컴퓨터에게 돌려줍니다.
         * @details 상대는 왼쪽을 본다. 5 는 서서 막기, 1 은 막지 않고 제자리에 앉기다(뒤가 아닌 아래라 가드가 없다).
         */
        [[nodiscard]] FUNCTION( DevCommand = "fighting.dummy", Tooltip = "Hold a numpad direction on the opponent and press these button bits once (direction 0 gives it back to the computer)" )
        bool holdOpponent( int32 direction, int32 buttons );

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 판이 열렸고 대전이 끝나지 않아 입력 명령을 받으면 true 입니다. */
        bool isAcceptingInput() const override;
        /** @brief 열린 대전입니다. 판이 열리지 않았으면 계약 위반으로 멈춥니다. */
        const FightingMatch& requireMatch() const;
        /** @brief 열린 무대 투표 · 밴픽과 그 후보입니다. 판이 열린 동안에만 부른다. */
        const FightingMatchSetup& getSetup() const { return _setup; }
        /** @brief 후보 id 의 표시 이름입니다(지금 단계의 무대 · 캐릭터 · 스타일). 판이 열린 동안에만 부른다. */
        const utf8* findChoiceName( const hashed_string& id ) const;
        /** @brief 이 디렉터의 사람이 맡은 쪽입니다. `settle` 이 대전 끝 알림의 승자를 이김 · 짐으로 옮기는 기준입니다. */
        virtual int32 getLocalPlayer() const { return kPlayer; }
        FUNCTION( Watch = "Fighting.Drafting", Tooltip = "1 while the stage is voted, the fighters are banned and picked or the styles are chosen" )
        int32 getDrafting() const { return _setup.isActive() ? 1 : 0; }
        FUNCTION( Watch = "Fighting.StageVoting", Tooltip = "1 while the stage is banned and voted" )
        int32 getStageVoting() const { return _setup.isStagePhase() ? 1 : 0; }
        FUNCTION( Watch = "Fighting.StageHalfSize", Tooltip = "Half size of the stage of the open match" )
        optional<float32> findStageHalfSize() const
        {
            return _match.transform( []( const FightingMatch& match )
            { return match.getSettings()._stageHalfSize; } );
        }
        FUNCTION( Watch = "Fighting.DraftBans", Tooltip = "Choices banned in the open draft" )
        int32 getDraftBanCount() const { return _setup.isActive() ? static_cast<int32>( _setup.findDraft()->getBans().size() ) : 0; }
        FUNCTION( Watch = "Fighting.Training", Tooltip = "1 while the match is a training match" )
        int32 getTraining() const { return _setup.isTraining() ? 1 : 0; }
        FUNCTION( Watch = "Fighting.PlayerHeight", Tooltip = "Height of the player fighter above the floor in metres" )
        optional<float32> findPlayerHeight() const
        {
            return _match.transform( []( const FightingMatch& match )
            { return match.getFighter( kPlayer )._y; } );
        }
        FUNCTION( Watch = "Fighting.PlayerProjectile", Tooltip = "Frames left of the projectile the player fighter fired (0 while none flies)" )
        optional<int32> findPlayerProjectile() const
        {
            return _match.transform( []( const FightingMatch& match )
            { return match.getFighter( kPlayer )._projectile._framesLeft; } );
        }
        /** @brief 캐릭터의 절대 자리입니다(무대 중심이 원점, y 는 점프 · 저글 높이). */
        AbsolutePosition getFighterPosition( int32 player ) const;
        /** @brief 캐릭터의 체력 비율(0..1)입니다. 판이 열리지 않았으면 0 입니다. */
        float32 computeHealthRatio( int32 player ) const;
        /** @brief 캐릭터의 파워 게이지 비율(0..1)입니다. 게이지가 없는 대전이면 0 입니다. */
        float32 computeMeterRatio( int32 player ) const;
        FUNCTION( Watch = "Fighting.PlayerMeter", Tooltip = "Power meter of the player fighter" )
        optional<int32> findPlayerMeter() const
        {
            return _match.transform( []( const FightingMatch& match )
            { return match.getFighter( kPlayer )._meter; } );
        }
        /** @brief 라운드의 남은 시간(초)입니다. */
        float32 computeSecondsRemaining() const;
        /** @brief 대전이 열리지 않았으면 비어 있는 감시 값입니다. */
        FUNCTION( Watch = "Fighting.OpponentHealth", Tooltip = "Health of the opponent fighter" )
        optional<int32> findOpponentHealth() const
        {
            return _match.transform( []( const FightingMatch& match )
            { return match.getFighter( kOpponent )._health; } );
        }
        int32 getPlayerRounds() const { return requireMatch().getRoundWins( kPlayer ); }
        int32 getOpponentRounds() const { return requireMatch().getRoundWins( kOpponent ); }
        FUNCTION( Watch = "Fighting.Round", Tooltip = "Fighting round number (1 = first)" )
        optional<int32> findRound() const { return _match.transform( &FightingMatch::getRound ); }
        /** @brief 대전 결과입니다(0 플레이어, 1 상대, 2 무승부, −1 끝나지 않음). */
        int32 getMatchWinner() const { return requireMatch().getMatchWinner(); }
        FUNCTION( Watch = "Fighting.PlayerWeapon", Tooltip = "Combo id of the weapon the player fighter holds (no value for a fighter without weapons)" )
        optional<hashed_string> findPlayerWeapon() const
        {
            if ( _match.has_value() == false )
                return nullopt;
            const FighterInstance& fighter = _match->getFighter( kPlayer );
            if ( fighter._pDef == nullptr || fighter._pDef->_listWeapon.empty() )
                return nullopt;
            return fighter._pDef->_listWeapon[static_cast<size_t>( fighter._weaponIndex )]._id;
        }
        FUNCTION( Watch = "Fighting.Distance", Tooltip = "Ground distance between the two fighters in metres" )
        optional<float32> findDistance() const { return _match.transform( &FightingMatch::computeDistance ); }
        FUNCTION( Watch = "Fighting.PlayerState", Tooltip = "FighterState name of the player fighter" )
        optional<FighterState> findPlayerState() const
        {
            return _match.transform( []( const FightingMatch& match )
            { return match.getFighter( kPlayer )._state; } );
        }
        FUNCTION( Watch = "Fighting.OpponentState", Tooltip = "FighterState name of the opponent fighter" )
        optional<FighterState> findOpponentState() const
        {
            return _match.transform( []( const FightingMatch& match )
            { return match.getFighter( kOpponent )._state; } );
        }
        FUNCTION( Watch = "Fighting.PlayerHealth", Tooltip = "Health of the player fighter" )
        optional<int32> findPlayerHealth() const
        {
            return _match.transform( []( const FightingMatch& match )
            { return match.getFighter( kPlayer )._health; } );
        }
        FUNCTION( Watch = "Fighting.PlayerRage", Tooltip = "1 while the player fighter is in rage" )
        optional<int32> findPlayerRage() const
        {
            return _match.transform( []( const FightingMatch& match )
            { return static_cast<int32>( match.getFighter( kPlayer )._bRage ); } );
        }
        FUNCTION( Watch = "Fighting.PlayerHeat", Tooltip = "Frames of heat left on the player fighter" )
        optional<int32> findPlayerHeat() const
        {
            return _match.transform( []( const FightingMatch& match )
            { return match.getFighter( kPlayer )._heatFrames; } );
        }
        FUNCTION( Watch = "Fighting.ComboHits", Tooltip = "Hits of the running combo on the opponent fighter" )
        optional<int32> findComboHits() const
        {
            return _match.transform( []( const FightingMatch& match )
            { return match.getFighter( kOpponent )._comboHits; } );
        }
        FUNCTION( Watch = "Fighting.PlayerRounds", Tooltip = "Rounds the player has won" )
        optional<int32> findPlayerRounds() const
        {
            return _match.transform( []( const FightingMatch& match )
            { return match.getRoundWins( kPlayer ); } );
        }

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

        /**
         * @brief 격투 프레임 한 걸음을 돌립니다(`updateMatch` 가 걸음마다 한 번). 기본은 플레이어 입력 명령(자동 플레이면 컴퓨터)과 컴퓨터 상대로 대전을 한 프레임 진행합니다.
         * @details 롤백 넷 세션 같은 파생 디렉터가 입력 출처와 진행을 바꿔 쓴다(허브 `RollbackFightingGameModeComponent`).
         */
        virtual void advanceStep( bool bAutoPlay );
        /** @brief true 면 무대 투표 · 밴픽을 `advanceStep` 이 진행합니다(롤백 넷 세션이 입력으로 진행). */
        virtual bool isSetupExternal() const { return false; }
        /** @brief 격투 프레임 하나의 시간입니다. */
        float32 getStepSeconds() const { return _timer.getStep().count(); }
        /** @brief `settle` 이 처리할 알림을 @p outListEvent 에 담습니다. 기본은 대전이 쌓은 알림을 비웁니다. */
        virtual void pollMatchEvents( vector<FightingEvent>& outListEvent );

        FightingMatch& requireMatch();
        /** @brief 무대 투표 · 밴픽의 상태입니다. 롤백 넷 세션이 입력으로 진행하고 되감습니다. */
        FightingMatchSetup& getMutableSetup() { return _setup; }
        /** @brief 받아 둔 입력 명령으로 한 걸음의 입력을 만듭니다. 모은 누름은 여기서 비운다. */
        InputFrame consumePlayerInput();
        /** @brief 컴퓨터가 쥔 @p player 의 한 걸음 입력입니다 — 멀면 다가가고, 닿으면 때리거나 물러선다. */
        InputFrame makeBotInput( int32 player );

    private:
        /** @brief 밴픽 · 스타일 고르기 한 프레임입니다. 컴퓨터 차례는 잠시 뒤 고를 수 있는 첫 후보를 고르고, 단계가 끝날 때마다 고른 무대 · 캐릭터 · 스타일로 대전을 새로 엽니다. */
        void updateDraft( GameSeconds frameTime, bool bAutoPlay );
        /** @brief 대전의 알림 하나의 소리를 쌓습니다 — 기술의 소리(시작 · 맞음 · 막힘)는 기술 표, 나머지는 알림마다 하나다. */
        void queueEventSound( const FightingEvent& event );
        /** @brief 알림을 로그로 내고 대전이 끝났으면 결과를 보여 주는 시간을 겁니다. */
        void settle();

    private:
        PROPERTY( Category = "Match", DisplayName = "Player Fighter", Tooltip = "Fighter id (catalog) of player 0" )
        CatalogKey<FighterDef> _playerFighter{};
        PROPERTY( Category = "Match", DisplayName = "Opponent Fighter", Tooltip = "Fighter id (catalog) of player 1" )
        CatalogKey<FighterDef> _opponentFighter{};
        PROPERTY( Category = "Match", DisplayName = "Stage Turns", Tooltip = "Stage ban and vote order such as 'b0 b1 p0 p1' over the catalog stages. Empty keeps the rules below" )
        string _stageTurns{};
        PROPERTY( Category = "Match", DisplayName = "Draft Turns", Tooltip = "Ban and pick order such as 'b0 b1 p0 p1' (0 player, 1 opponent). Empty keeps the two fighters above" )
        string _draftTurns{};
        PROPERTY( Category = "Match", DisplayName = "Draft Time", Tooltip = "Time limit of one ban or pick", Min = 1.0, Units = s )
        Duration _draftTime{ Duration::fromSeconds( 10 ) };
        PROPERTY( Transient )
        FightingMatchSetup _setup{}; ///< 무대 투표 · 밴픽 · 스타일 고르기와 고른 것. 고른 것은 `serializeGameState` 가 싣고, 진행 중에는 상태를 저장하지 않는다
        PROPERTY( Category = "Match", DisplayName = "Rules", Tooltip = "Match rules (frames are 1/60 s)" )
        FightingRules _rules{};
        PROPERTY( Category = "Computer", DisplayName = "Think Frames", Tooltip = "Frames between two decisions of a computer fighter", Min = 1 )
        int32 _cpuThinkFrames{ 18 };
        PROPERTY( Category = "Computer", DisplayName = "Attack Range", Tooltip = "Floor distance inside which a computer fighter attacks instead of walking in", Min = 0.1, Units = m )
        float32 _cpuAttackRange{ 1.1f };
        PROPERTY( Category = "Computer", DisplayName = "Attack Chance", Tooltip = "Chance to attack (otherwise it backs off and guards) at a decision in range", Min = 0.0, Max = 1.0 )
        float32 _cpuAttackChance{ 0.6f };
        PROPERTY( Required, Category = "Sound", DisplayName = "FightingEventType Sounds", Tooltip = "Sound event per FightingEventType; an empty value is silent (every key must be written)" )
        EnumArray<FightingEventType, hashed_string> _arrEventSound;

        BoundAssetRef<FighterCatalog> _pCatalog;
        PROPERTY( CustomState )
        optional<FightingMatch> _match; ///< 비어 있으면 판이 열리지 않았다. 읽을 때 같은 캐릭터로 새로 연다(`optionalValue`)
        PROPERTY( RuntimeState )
        FixedStepTimer _timer{}; ///< 걸음 하나가 격투 프레임 하나(1/60 초)다
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        FightingAIState _arrAIState[FightingMatch::kPlayerCount]{};
        PROPERTY( Transient )
        vector<FightingEvent> _listEvent;
        PROPERTY( Transient )
        uint16 _queuedButtons; ///< 다음 걸음이 쓸 버튼 누름 — 클라이언트 입력이라 싣지 않는다
        PROPERTY( Transient )
        uint16 _heldOpponentButtons; ///< 개발 명령 `fighting.dummy` 가 다음 걸음에 누를 버튼
        PROPERTY( Transient )
        uint8 _commandDirection; ///< 마지막 입력 명령의 방향(넘패드) — 클라이언트 입력이라 싣지 않는다
        PROPERTY( Transient )
        uint8 _heldOpponentDirection; ///< 개발 명령 `fighting.dummy` 가 상대에게 쥐인 방향. 0 이면 컴퓨터가 쥔다
    };
} // namespace sw
