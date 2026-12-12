/**
 * @file InteractionProgress.h
 * @brief 진행형 상호작용입니다. 발전기 수리, 동료 부활, 문 따기, 조리, 시체 뒤지기처럼 "붙어 있는 동안 차오르는" 일을 다룹니다.
 * @details 여럿이 붙으면 빨라지고(인원 배율), 끊기면 처음부터 다시 시작하거나 유지하며, 아무도 없으면 줄어든다(데드 바이 데이라이트의 발전기 퇴행).
 *          붙어 있는 동안 가끔 스킬 체크가 뜬다. 판정은 `TimingJudge` 를 참조해서 하고, 간격과 대상은 `GameRandom` 시드로 정하므로 같은 시드에서 같은 결과가 반복된다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/Random/GameRandom.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class TimingJudge;
    class ValidationContext;
    struct TimingWindow;

    /** @brief 상호작용 하나의 규칙입니다. */
    struct SW_GAME_API InteractionDesc
    {
        vector<float32> _listParticipantScale{};                                  ///< [n-1] 이 n 명일 때의 속도 배율이다. 비어 있으면 `1 + (n-1) × _extraParticipantScale` 를 쓰고, 목록보다 많으면 마지막 값을 쓴다
        StatBlock       _gradeBonus{};                                            ///< 스킬 체크 등급에 따라 더하는 진행량(0..1). 없는 등급은 `_skillCheckBonus` 를 쓴다
        Duration        _durationSeconds{ Duration::fromSeconds( 10 ) };          ///< 혼자서 0 에서 1 까지 채우는 데 걸리는 시간
        float32         _extraParticipantScale{ 0.8f };                           ///< 목록이 없을 때 한 명 늘 때마다 더하는 배율
        float32         _regressionRate{ 0.0f };                                  ///< 아무도 없을 때 초당 줄어드는 진행량(0..1). 0 이면 그대로 유지한다
        Duration        _skillCheckIntervalSeconds{};                             ///< 스킬 체크 사이의 평균 길이(±50 %). 0 이면 스킬 체크가 없다
        Duration        _skillCheckLeadTimeSeconds{ Duration::fromSeconds( 1 ) }; ///< 체크가 뜬 뒤 목표 시각까지의 시간. 바늘이 판정 구역에 닿는 때이다
        float32         _skillCheckBonus{ 0.0f };                                 ///< 맞혔을 때의 기본 보너스 진행량
        float32         _skillCheckPenalty{ 0.1f };                               ///< 놓쳤을 때 깎는 진행량
        int32           _maxParticipants{ 1 };
        uint8           _bResetOnInterrupt{ SW_FALSE };   ///< 모두 떠나면 처음부터 다시 시작할지 여부(문 따기). 아니면 유지한다(발전기)
        uint8           _bSkillCheckFailNoise{ SW_TRUE }; ///< 놓치면 소음을 알린다. 살인마에게 위치가 드러난다

        /** @brief @p participantCount 명일 때의 속도 배율입니다. 0 명이면 0 입니다. */
        float32 computeParticipantScale( int32 participantCount ) const;
    };
} // namespace sw

namespace sw
{
    /** @brief 상호작용에서 일어난 일입니다. */
    struct InteractionEvent
    {
        enum class Kind : uint8
        {
            Joined = 0,
            Left,
            Interrupted, ///< 마지막 사람이 끝내기 전에 떠났다(`_value` 는 남은 진행량)
            Completed,
            SkillCheckStarted, ///< `_participantID` 가 `_value` 시각(이 상호작용의 시계)에 눌러야 한다
            SkillCheckSucceeded,
            SkillCheckFailed, ///< `_bNoise` 가 켜져 있으면 소음이 난다
            RegressionStarted ///< 아무도 없어서 줄기 시작했다
        };
        hashed_string _grade{}; ///< 스킬 체크 성공 등급
        float32       _value{ 0.0f };
        uint32        _participantID{ 0 };
        Kind          _kind{ Kind::Joined };
        uint8         _bNoise{ SW_FALSE };
    };
} // namespace sw

namespace sw
{
    /**
     * @class InteractionProgress
     * @brief 진행량 0..1 하나와 붙어 있는 사람 목록을 담습니다. 시간은 `update` 로 진행하고, 스킬 체크를 누른 시각은 `getTime()` 과 같은 시계로 넘깁니다.
     * @details 스킬 체크는 붙어 있는 사람 중 하나에게 뜬다. 누구에게 뜰지는 시드로 정한다. 응답이 없거나 판정 창 밖이면 실패로 처리해 진행량을 깎고, 맞히면 등급 보너스를 더한다.
     *          판정기가 없거나 간격이 0 이면 스킬 체크는 뜨지 않는다. 끝나면 더 움직이지 않으며, `reset` 으로 다시 시작할 수 있다.
     */
    REFLECT( ReadValidate = validateRead )
    class SW_GAME_API InteractionProgress
    {
    public:
        REFLECT_BODY();

        InteractionProgress();

        /**
         * @brief 규칙, 판정기, 시드를 정하고 처음 상태로 되돌립니다. 판정기는 소유하지 않고 참조만 하며 nullptr 일 수 있습니다.
         * @return 걸리는 시간이 0.001 초보다 짧거나 참가자 상한이 1 보다 작으면 오류를 남기고 false 입니다(올려 받지 않는다). 그러면 상태는 그대로입니다.
         *         규칙에 목록 필드가 있어 리플렉션 범위로 선언하지 못한 두 수치만 손으로 본다.
         */
        [[nodiscard]] bool initialize( const InteractionDesc& config, const TimingJudge* pJudge, uint32 seed );
        /** @brief 진행량, 참가자, 시계를 처음으로 되돌립니다. 시드도 처음 값으로 되돌립니다. */
        void reset();

        /** @brief 붙습니다. 이미 붙었거나, 가득 찼거나, 끝났으면 false 입니다. */
        bool join( uint32 participantID );
        /** @brief 떠납니다. 붙어 있지 않았으면 false 입니다. */
        bool leave( uint32 participantID );
        void update( GameSeconds frameTime );
        /**
         * @brief 스킬 체크에 응답합니다. @p pressTime 은 `getTime()` 시계의 시각입니다.
         * @return 그 사람에게 뜬 체크가 있어서 판정했으면 true 입니다. 성공과 실패는 이벤트로 알립니다. 체크가 없으면 false 입니다.
         */
        bool respondSkillCheck( uint32 participantID, float32 pressTime );
        /** @brief 진행량을 바로 정합니다. 세이브와 디버그에 씁니다. */
        void setProgress( float32 progress );

        float32                getProgress() const { return _progress; }
        float32                getTime() const { return _time; }
        bool                   isCompleted() const { return _bCompleted == SW_TRUE; }
        bool                   hasParticipant( uint32 participantID ) const;
        int32                  getParticipantCount() const { return static_cast<int32>( _listParticipant.size() ); }
        bool                   hasPendingSkillCheck() const { return _bSkillCheckPending == SW_TRUE; }
        float32                getSkillCheckTargetTime() const { return _skillCheckTarget; }
        uint32                 getSkillCheckParticipant() const { return _skillCheckParticipant; }
        const InteractionDesc& getConfig() const { return _config; }
        /** @brief 쌓인 이벤트를 @p outListEvent 뒤에 추가하고 비웁니다. */
        void pollEvents( vector<InteractionEvent>& outListEvent );
        /** @brief 쌓인 알림을 꺼내지 않고 버립니다. 상태를 읽은 뒤 처리기도 부른다. */
        void discardEvents() { _eventBuffer.clear(); }

        /**
         * @brief 참가자, 시드, 난수, 진행량, 시계, 스킬 체크(대상, 남은 시간, 목표 시각, 대기), 끝남, 퇴행(리플렉션 상태 칸)을 씁니다. 규칙과 판정기는 `initialize` 가 받은 것이므로 저장하지 않고, 알림은 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트로 상태를 복원합니다. 참가자가 규칙의 상한을 넘거나 데이터가 깨졌으면 false 를 반환하고 상태는 바뀌지 않습니다.
         */
        SW_DECLARE_STATE_IO();
        /** @brief 읽기 검사입니다(참가자 수는 규칙의 상한 이하). 상호작용을 칸으로 든 형식의 상태 읽기도 이 검사를 탄다. */
        void validateRead( ValidationContext& context ) const;

    private:
        void addProgress( float32 delta );
        void scheduleSkillCheck();
        /** @brief 맞힌 판정 창으로 체크를 끝냅니다. nullptr 이면 창 밖이거나 응답이 없었던 실패입니다. */
        void resolveSkillCheck( const TimingWindow* pWindow );
        void pushEvent( InteractionEvent::Kind kind, uint32 participantID, float32 value = 0.0f );

    private:
        PROPERTY( Transient )
        InteractionDesc _config; ///< 규칙이다 — `initialize` 가 넣고 상태 바이트에는 싣지 않는다(읽기 검사가 이 값을 본다)
        PROPERTY( RuntimeState )
        vector<uint32> _listParticipant{}; ///< 붙은 순서
        PROPERTY( Transient )
        NotificationBuffer<InteractionEvent> _eventBuffer;
        const TimingJudge*                   _pJudge;
        PROPERTY( RuntimeState )
        GameRandom _random;
        PROPERTY( RuntimeState )
        uint32 _seed{ GameRandom::kDefaultSeed };
        PROPERTY( RuntimeState )
        uint32 _skillCheckParticipant{ 0 };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        float32 _progress{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _time{ 0.0f };
        PROPERTY( RuntimeState )
        Countdown _skillCheckCountdown{}; ///< 다음 체크까지 남은 시간. 참가자가 있는 동안에만 줄어든다
        PROPERTY( RuntimeState )
        float32 _skillCheckTarget{ 0.0f };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bCompleted{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bSkillCheckPending{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bRegressing{ SW_FALSE };
    };
} // namespace sw
