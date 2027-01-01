/**
 * @file HiddenRoleRound.h
 * @brief 숨은 역할 한 판의 상태와 규칙입니다. 임무 · 처치 · 시신 신고 · 긴급 회의 · 투표 · 유령 · 조명 파괴 · 환풍구 · 근접 음성과 봇.
 * @details Among Us · Goose Goose Duck 의 규칙(보안관, 시신을 먹는 독수리 포함)을 한 화면 크기로 줄인 것이다. 평면(x, z)에서 돌고 벽은 축 정렬 상자다.
 *          플레이어 0 은 호스트이고, 접속한 사람의 자리(`setHumanMask`)를 뺀 나머지는 봇이다. 근접 음성은 거리와 벽이 누가 듣는지를 정하고(소리는 `SeatNetSessionComponent` 가 나른다),
 *          들은 사람은 말한 이가 아는 범인을 함께 안다. 접속한 사람에게는 `makeSeatView` 로 가린 판만 보낸다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    ENUM()
    enum class HiddenRoleRole : uint8
    {
        Random   ENUMERATOR( DisplayName = "Random" ) = 0, ///< 대기 화면의 희망 역할 — 배정하지 않는다
        Crew     ENUMERATOR( DisplayName = "Crew" ),
        Sheriff  ENUMERATOR( DisplayName = "Sheriff" ), ///< 처치할 수 있다. 시민 편을 쏘면 함께 쓰러진다
        Impostor ENUMERATOR( DisplayName = "Impostor" ),
        Vulture  ENUMERATOR( DisplayName = "Vulture" ), ///< 시신을 정한 수만큼 먹으면 혼자 이긴다
        Count,
    };

    ENUM()
    enum class HiddenRolePhase : uint8
    {
        Lobby = 0, ///< 희망 역할을 고른다
        Playing,
        Meeting, ///< 토론 뒤 투표
        Finished,
    };

    /** @brief 화면에 보일 마지막 사건입니다. */
    ENUM()
    enum class HiddenRoleEvent : uint8
    {
        None = 0,
        Downed,
        BodyReported,
        EmergencyCalled,
        Ejected,
        NobodyEjected,
        LightsSabotaged,
        LightsFixed,
        BodyEaten,
        Spoke,
    };

    ENUM()
    enum class HiddenRoleWinner : uint8
    {
        None = 0,
        Crew,
        Impostor,
        Vulture,
    };

    /** @brief 벽 하나(축 정렬 상자)입니다. 시야와 살아 있는 사람의 걸음 · 목소리를 막습니다. */
    REFLECT()
    struct HiddenRoleWall
    {
        REFLECT_BODY();
        PROPERTY()
        float2 _center{};
        PROPERTY()
        float2 _half{};
    };

    /** @brief 판의 지도와 조절 값입니다(씬 데이터). */
    REFLECT()
    struct HiddenRoleRules
    {
        REFLECT_BODY();

        PROPERTY( Min = 3, Max = 16 )
        int32 _playerCount{ 6 };
        PROPERTY( Min = 1, Max = 3 )
        int32 _impostorCount{ 1 };
        PROPERTY()
        bool _bSheriff{ true };
        PROPERTY()
        bool _bVulture{ true };
        PROPERTY( Min = 1 )
        int32 _vultureBodyCount{ 2 };
        PROPERTY( Min = 1, Max = 8 )
        int32 _taskPerPlayer{ 3 };
        PROPERTY( Min = 0 )
        int32 _emergencyCount{ 1 };
        PROPERTY( Min = 1.0 )
        float32 _halfExtent{ 12.0f };
        PROPERTY( Min = 0.1 )
        float32 _moveSpeed{ 4.0f };
        PROPERTY( Min = 0.1 )
        float32 _interactRange{ 1.4f };
        PROPERTY( Min = 0.1 )
        float32 _killRange{ 1.2f };
        PROPERTY( Min = 0.1 )
        float32 _visionRange{ 8.0f };
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _darkVisionScale{ 0.35f };
        PROPERTY( Min = 0.1 )
        float32 _voiceRange{ 5.0f };
        PROPERTY( Units = s )
        Duration _killCooldown{ Duration::fromSeconds( 20 ) };
        PROPERTY( Units = s )
        Duration _sabotageCooldown{ Duration::fromSeconds( 30 ) };
        PROPERTY( Units = s )
        Duration _discussionTime{ Duration::fromSeconds( 5 ) };
        PROPERTY( Units = s )
        Duration _votingTime{ Duration::fromSeconds( 20 ) };
        PROPERTY( Units = s )
        Duration _taskTime{ Duration::fromSeconds( 2 ) };
        PROPERTY( Units = s )
        Duration _speechTime{ Duration::fromSeconds( 1 ) };
        PROPERTY()
        float2 _buttonPosition{};
        PROPERTY()
        float2 _lightPanelPosition{};
        PROPERTY( MaxCount = 32 )
        vector<float2> _listTaskPosition{}; ///< 한 사람의 임무가 비트 하나라 마스크의 비트 수까지다(`HiddenRolePlayer::kMaxTaskCount`)
        PROPERTY( MaxCount = ReadLimits::kMaxContentCount )
        vector<float2> _listVentPosition{};
        PROPERTY( MaxCount = ReadLimits::kMaxContentCount )
        vector<HiddenRoleWall> _listWall{};
    };

    /** @brief 한 사람의 상태입니다. */
    REFLECT()
    struct HiddenRolePlayer
    {
        REFLECT_BODY();
        static constexpr int32 kNoVote       = -2; ///< 아직 던지지 않았다
        static constexpr int32 kSkip         = -1; ///< 건너뛰기 · 아는 범인 없음
        static constexpr int32 kNoTask       = -1; ///< 하고 있는 임무 없음(저장 상태)
        static constexpr int32 kMaxTaskCount = 32; ///< 임무 마스크의 비트 수

        PROPERTY()
        float2 _position{};
        PROPERTY()
        float2 _bodyPosition{};
        PROPERTY()
        float2 _calledPosition{}; ///< 목소리를 듣고 가 볼 자리
        PROPERTY()
        Countdown _killTimer{};
        PROPERTY()
        Countdown _taskTimer{};
        PROPERTY()
        Countdown _speakTimer{};
        PROPERTY()
        uint32 _taskMask{ 0 };
        PROPERTY()
        uint32 _doneMask{ 0 };
        PROPERTY()
        int32 _currentTask{ kNoTask };
        PROPERTY()
        int32 _suspect{ kSkip };
        PROPERTY()
        int32 _vote{ kNoVote };
        PROPERTY()
        int32 _emergencyLeft{ 0 };
        PROPERTY()
        HiddenRoleRole _role{ HiddenRoleRole::Crew };
        PROPERTY()
        bool _bAlive{ true };
        PROPERTY()
        bool _bBody{ false };
        PROPERTY()
        bool _bCalled{ false };
    };

    /** @brief 한 판입니다. 명령은 그 때에 할 수 없으면 false 를 돌려주고 아무것도 바꾸지 않습니다. */
    REFLECT( ReadValidate = validateRead )
    class SW_KIT_API HiddenRoleRound
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kLocalPlayer = 0;
        static constexpr int32 kNoPlayer    = -1;
        /** @brief 가린 판에서 안 보이는 사람을 놓는 자리입니다(어느 시야 거리보다 멀다). */
        static constexpr float32 kUnseenCoordinate = 100000.0f;

        /** @brief 역할 · 임무를 나눠 판을 엽니다. 플레이어 @p preferredSeat 는 @p preferred 역할을 받습니다(그 역할이 판에 없으면 아무 역할). */
        [[nodiscard]] bool start( const HiddenRoleRules& rules, HiddenRoleRole preferred, uint32 seed, int32 preferredSeat = kLocalPlayer );
        /** @brief @p deltaTime 만큼 봇 · 시계를 돌립니다. @p bControlLocal 이면 플레이어 0 도 봇이 몹니다. */
        void update( const HiddenRoleRules& rules, GameSeconds deltaTime, bool bControlLocal );
        /** @brief 사람의 걸음입니다(길이 1 이하). */
        void move( const HiddenRoleRules& rules, int32 playerIndex, const float2& direction, GameSeconds deltaTime );
        /** @brief 사람 @p playerIndex 가 @p position 에서 @p direction 으로 @p seconds 동안 걸은 자리입니다(벽을 따라 미끄러지고 유령은 지난다). 규칙과 클라이언트의 자기 몸 예측이 함께 쓴다. */
        float2 computeMove( const HiddenRoleRules& rules, int32 playerIndex, const float2& position, const float2& direction, float32 seconds ) const;
        /**
         * @brief 자리에서 할 수 있는 일 하나를 합니다: 독수리는 시신 먹기, 신고, 긴급 회의, 조명 고치기, 환풍구, 임무 시작.
         * @details @p bMayCallMeeting 이 false 면 긴급 회의는 부르지 않습니다(다른 일을 하러 버튼 앞을 지나는 봇).
         */
        [[nodiscard]] bool interact( const HiddenRoleRules& rules, int32 playerIndex, bool bMayCallMeeting = true );
        /** @brief 살인자 · 보안관이 가장 가까운 사람을 쓰러뜨립니다. */
        [[nodiscard]] bool attack( const HiddenRoleRules& rules, int32 playerIndex );
        /** @brief 살인자가 조명을 끕니다. */
        [[nodiscard]] bool sabotage( const HiddenRoleRules& rules, int32 playerIndex );
        /** @brief 회의에서 @p target(`kSkip` 은 건너뛰기)에게 투표합니다. 모두 던지면 바로 셉니다. */
        [[nodiscard]] bool vote( const HiddenRoleRules& rules, int32 voterIndex, int32 target );
        /** @brief 근접 음성 한 마디입니다. 들은 사람은 말한 이가 아는 범인을 알고, 봇은 말한 자리로 와 봅니다. */
        void speak( const HiddenRoleRules& rules, int32 speakerIndex );
        /** @brief 처치 · 추방과 같은 길로 한 사람을 쓰러뜨립니다(개발 명령 · 테스트의 판 만들기). */
        void downPlayer( const HiddenRoleRules& rules, int32 playerIndex );
        /** @brief 개발 명령 · 시나리오가 사람을 놓는 자리입니다. */
        void placePlayer( int32 playerIndex, const float2& position );
        void setBotsFrozen( bool bFrozen ) { _bBotsFrozen = bFrozen; }
        /** @brief 접속한 사람이 쥔 자리의 비트 마스크입니다. 그 자리는 봇이 몰지 않습니다. */
        void setHumanMask( uint32 mask ) { _humanMask = mask; }
        /** @brief 자리 @p seat 가 알 수 있는 것만 남긴 사본입니다. 남의 역할 · 임무 · 투표와 안 보이는 위치 · 죽음을 지웁니다(끝난 판은 모두 공개). */
        HiddenRoleRound makeSeatView( const HiddenRoleRules& rules, int32 seat ) const;
        /** @brief @p listenerIndex 에게 @p speakerIndex 의 목소리가 들리는 세기([0, 1])입니다. 회의는 1, 그 밖은 거리에 따라 줄어듭니다. */
        float32 computeVoiceGain( const HiddenRoleRules& rules, int32 listenerIndex, int32 speakerIndex ) const;

        bool canSee( const HiddenRoleRules& rules, int32 viewerIndex, const float2& point ) const;
        bool canHear( const HiddenRoleRules& rules, int32 listenerIndex, int32 speakerIndex ) const;
        /** @brief @p speakerIndex 의 말을 듣는 산 사람 수입니다. */
        int32 countListeners( const HiddenRoleRules& rules, int32 speakerIndex ) const;
        /** @brief 아직 안 한 임무 자리입니다. */
        optional<int32> findNextTask( int32 playerIndex ) const;
        /** @brief 플레이어 0 을 뺀 산 사람 가운데 @p role 인 첫 번째입니다. */
        optional<int32> findLivingOther( HiddenRoleRole role ) const;
        /** @brief 남은 시신 가운데 첫 번째의 주인입니다. */
        optional<int32> findBody() const;

        HiddenRolePhase                 getPhase() const { return _phase; }
        HiddenRoleWinner                getWinner() const { return _winner; }
        HiddenRoleEvent                 getEvent() const { return _event; }
        int32                           getEventSubject() const { return _eventSubject; }
        const vector<HiddenRolePlayer>& getPlayers() const { return _listPlayer; }
        int32                           getAliveCount() const;
        int32                           getTaskDoneCount() const;
        int32                           getTaskTotalCount() const;
        int32                           getMeetingCount() const { return _meetingCount; }
        bool                            isVotingOpen() const { return _phase == HiddenRolePhase::Meeting && _discussionTimer.isActive() == false; }
        bool                            isLightsOut() const { return _bLightsOut; }
        /** @brief @p seat 의 편이 이겼으면 true 입니다(`Finished` 에서). */
        bool isWinner( int32 seat ) const;

        SW_DECLARE_STATE_IO();
        void validateRead( ValidationContext& context ) const;

    private:
        void updateBot( const HiddenRoleRules& rules, int32 playerIndex, GameSeconds deltaTime );
        void walkTo( const HiddenRoleRules& rules, int32 playerIndex, const float2& goal, GameSeconds deltaTime );
        void updateTask( const HiddenRoleRules& rules, int32 playerIndex, GameSeconds deltaTime );
        void callMeeting( const HiddenRoleRules& rules, int32 callerIndex, HiddenRoleEvent event );
        void closeMeeting( const HiddenRoleRules& rules );
        void castBotVotes( const HiddenRoleRules& rules );
        void decideWinner( const HiddenRoleRules& rules );
        void setEvent( HiddenRoleEvent event, int32 subject );
        bool isValidPlayer( int32 playerIndex ) const { return 0 <= playerIndex && playerIndex < static_cast<int32>( _listPlayer.size() ); }

    private:
        PROPERTY( RuntimeState )
        vector<HiddenRolePlayer> _listPlayer{};
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        Countdown _discussionTimer{};
        PROPERTY( RuntimeState )
        Countdown _votingTimer{};
        PROPERTY( RuntimeState )
        Countdown _sabotageTimer{};
        PROPERTY( RuntimeState )
        int32 _eventSubject{ kNoPlayer };
        PROPERTY( RuntimeState )
        int32 _meetingCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _eatenCount{ 0 };
        PROPERTY( RuntimeState )
        HiddenRolePhase _phase{ HiddenRolePhase::Lobby };
        PROPERTY( RuntimeState )
        HiddenRoleWinner _winner{ HiddenRoleWinner::None };
        PROPERTY( RuntimeState )
        HiddenRoleEvent _event{ HiddenRoleEvent::None };
        PROPERTY( RuntimeState )
        bool _bLightsOut{ false };
        PROPERTY( RuntimeState )
        bool _bBotsFrozen{ false };
        PROPERTY( RuntimeState )
        int32 _hiddenTaskDone{ 0 }; ///< 가린 판에서 지운 사람들의 끝낸 임무 수
        PROPERTY( RuntimeState )
        int32 _hiddenTaskTotal{ 0 };
        PROPERTY( NoSave )
        uint32 _humanMask{ 0 }; ///< 접속에서 매 프레임 다시 정한다(저장 상태 아님)
    };
} // namespace sw
