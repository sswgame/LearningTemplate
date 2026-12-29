/**
 * @file TrainingComponent.h
 * @brief 수련(훈련장 · 스승 · 허수아비)입니다. 수련 과정이 게임 시간을 들여 경험치 · 숙련도 · 스킬을 주고, 피해 측정 허수아비가 기록을 잽니다.
 * @details 수련 대상 오브젝트에 `TrainingComponent` 를, 표적 오브젝트(능력 컴포넌트와 체력 어트리뷰트가 있는 것)에 `TrainingDummyComponent` 를 붙입니다.
 *          보상은 같은 오브젝트의 `CharacterGrowthComponent` 가, 비용은 지갑(`WalletComponent`)이 처리합니다. 시간은 씬 게임 시간이라 정지 · 배속을 따릅니다.
 *          격투 게임 훈련 모드처럼 콤보 수 · 초당 피해를 재고, 승급 시험은 그 기록으로 판정합니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AttributeChangeData;
    struct SaveGameLoadedEvent;

    /** @brief 허수아비가 잰 한 판의 기록입니다. */
    struct TrainingRecord
    {
        float32 _damage{ 0.0f };
        float32 _span{ 0.0f }; ///< 첫 타부터 마지막 타까지(초)
        int32   _hitCount{ 0 };
        int32   _combo{ 0 };
        int32   _bestCombo{ 0 };
    };

    /**
     * @class TrainingDummyComponent
     * @brief 맞은 피해 · 타수 · 콤보를 재고 체력을 되채우는 연습 표적입니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Training Dummy", Tooltip = "Measures damage, hits and combos taken by this object and refills its health" )
    class SW_GAME_API TrainingDummyComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( TrainingDummyComponent );

        explicit TrainingDummyComponent( GameObject& owner );
        ~TrainingDummyComponent() override = default;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 기록을 지웁니다(승급 시험 시작 · 연습 다시 하기). */
        FUNCTION( DevCommand = "dummy.reset", Tooltip = "Clear the measured record" )
        bool resetRecord();
        /** @brief 개발 명령 `dummy.strike <object> <amount>` — 체력 어트리뷰트를 깎아 한 대 때립니다. */
        FUNCTION( DevCommand = "dummy.strike", Tooltip = "Strike the dummy once for the given damage" )
        bool strike( float32 amount );

        const TrainingRecord& getRecord() const { return _record; }
        FUNCTION( Watch = "Dummy.Damage", Tooltip = "Total damage of the measured record" )
        float32 getTotalDamage() const { return _record._damage; }
        FUNCTION( Watch = "Dummy.Hits", Tooltip = "Hits of the measured record" )
        int32 getHitCount() const { return _record._hitCount; }
        FUNCTION( Watch = "Dummy.BestCombo", Tooltip = "Longest combo of the measured record" )
        int32 getBestCombo() const { return _record._bestCombo; }
        /** @brief 첫 타부터 마지막 타까지의 초당 피해입니다. 한 대뿐이면 0 입니다. */
        FUNCTION( Watch = "Dummy.DamagePerSecond", Tooltip = "Damage per second from the first to the last hit" )
        float32 computeDamagePerSecond() const { return _record._span > 0.0f ? _record._damage / _record._span : 0.0f; }

    private:
        void onHealthChanged( const AttributeChangeData& change );

    private:
        PROPERTY( Category = "Training", DisplayName = "Combo Window", Tooltip = "Longest gap between hits of one combo", Min = 0.0, Units = s )
        Duration _comboWindow{ Duration::fromMilliseconds( 1500 ) };

        PROPERTY( Transient )
        TrainingRecord _record{};
        PROPERTY( Transient )
        Subscription _healthSubscription{};
        PROPERTY( Transient )
        float32 _sinceHit{ 0.0f };
    };

    /** @brief 수련 과정 하나의 씬 데이터입니다. */
    REFLECT()
    struct SW_GAME_API TrainingDrillDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Tooltip = "Game time the drill takes", Min = 0.0, Units = s )
        Duration _duration{ Duration::fromMilliseconds( 10000 ) };
        PROPERTY( Min = 0, Tooltip = "Money paid to start, in the currency of the trainee's wallet" )
        int64 _cost{ 0 };
        PROPERTY( Min = 0, Max = 100, Tooltip = "Fatigue added on completion" )
        int32 _fatigue{ 10 };
        PROPERTY( Min = 0, Tooltip = "Rank needed to start" )
        int32 _requiresRank{ 0 };
        PROPERTY( Min = 0, Tooltip = "Character experience given on completion" )
        int32 _experience{ 0 };
        PROPERTY( Tooltip = "Ability whose proficiency grows; empty is none" )
        hashed_string _ability{};
        PROPERTY( Min = 0 )
        int32 _abilityExperience{ 0 };
        PROPERTY( Tooltip = "Skill taught without spending points (manual or trainer); empty is none" )
        hashed_string _skill{};
        PROPERTY( Tooltip = "Object that must be within range to start (trainer or training ground); empty is anywhere" )
        hashed_string _trainer{};
        PROPERTY( Min = 0.0, Tooltip = "Range to the trainer" )
        float32 _trainerRange{ 4.0f };
        PROPERTY( Tooltip = "Object with a Training Dummy that is measured during the drill (a sparring partner fights back); empty is no trial" )
        hashed_string _trialDummy{};
        PROPERTY( Min = 0, Tooltip = "Trial: longest combo needed" )
        int32 _trialCombo{ 0 };
        PROPERTY( Min = 0.0, Tooltip = "Trial: total damage needed" )
        float32 _trialDamage{ 0.0f };
        PROPERTY( Min = 0, Tooltip = "Trial: most sparring hits that may be taken; 0 is no limit" )
        int32 _trialHitLimit{ 0 };
        PROPERTY( Tooltip = "Completing (and passing) raises the training rank" )
        bool _bPromote{ false };
    };

    /** @brief `training.start` 액션의 칸입니다. */
    REFLECT()
    struct SW_GAME_API TrainingStartParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Drill id" )
        hashed_string _drill{};
    };

    /** @brief 수련 시작의 결과입니다. */
    ENUM()
    enum class TrainingResult : uint8
    {
        Started        ENUMERATOR( DisplayName = "Started" ) = 0,
        UnknownDrill   ENUMERATOR( DisplayName = "Unknown drill" ),
        Busy           ENUMERATOR( DisplayName = "Busy with another drill" ), ///< 다른 과정을 하고 있다
        Tired          ENUMERATOR( DisplayName = "Too tired" ),               ///< 피로가 끝까지 찬다
        RankTooLow     ENUMERATOR( DisplayName = "Rank too low" ),            ///< 승급이 모자란다
        NoTrainer      ENUMERATOR( DisplayName = "No trainer nearby" ),       ///< 스승 · 수련장이 가까이 없다
        NoTrialDummy   ENUMERATOR( DisplayName = "No training dummy" ),       ///< 시험 표적이 없다
        NotEnoughMoney ENUMERATOR( DisplayName = "Not enough money" ),
    };

    /**
     * @class TrainingComponent
     * @brief 한 캐릭터의 수련 과정 목록과 진행 · 피로 · 승급 상태입니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Training", Tooltip = "Drills that take game time and raise experience, proficiency, skills and rank" )
    class SW_GAME_API TrainingComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( TrainingComponent );

        static constexpr int32 kMaxFatigue = 100;
        /** @brief 진행 상태를 코덱 상태 바이트로 싣습니다(`io.reflected`). */
        static constexpr bool kStateBytesRoot = true;

        explicit TrainingComponent( GameObject& owner );
        ~TrainingComponent() override = default;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 지금 시작할 수 있는지만 봅니다. 시작하지도 값을 치르지도 않습니다(화면이 줄을 켜고 끄는 데 씁니다). */
        [[nodiscard]] TrainingResult evaluateStart( const hashed_string& drillID );
        [[nodiscard]] TrainingResult start( const hashed_string& drillID );
        /** @brief 개발 명령 `train.away <object> <seconds>` — 게임을 끈 시간을 흉내 냅니다. */
        FUNCTION( DevCommand = "train.away", Tooltip = "Advance training as if the game had been closed for the given seconds" )
        bool simulateAway( float32 seconds );
        /** @brief 대련 상대가 때렸습니다. 타수를 세고 체력을 깎습니다(1 아래로는 깎지 않습니다). 대련 중이 아니면 false 입니다. */
        bool receiveSparHit( float32 damage );
        /** @brief 지금 과정의 표적(대련 상대)이 @p objectName 인지 봅니다. */
        bool isSparringWith( const hashed_string& objectName ) const;

        const vector<TrainingDrillDef>& getDrills() const { return _drills; }
        const hashed_string&            getActiveDrill() const { return _drill; }
        /** @brief 지금 과정의 남은 게임 시간(초)입니다. 쉬고 있으면 0 입니다. */
        float32 computeRemainingSeconds() const;
        bool    isDrillRepeating() const { return _bRepeat == SW_TRUE; }
        void    setDrillRepeat( bool bRepeat ) { _bRepeat = bRepeat ? SW_TRUE : SW_FALSE; }
        /** @brief 하던 과정을 그만둡니다. 낸 비용은 돌려받지 않습니다. */
        FUNCTION( DevCommand = "train.cancel", Tooltip = "Cancel the current drill" )
        bool cancel();
        /** @brief 개발 명령 `train.start <object> <drill>` — 시작했으면 true. */
        FUNCTION( DevCommand = "train.start", Tooltip = "Start a training drill" )
        bool startByName( const hashed_string& drillID ) { return start( drillID ) == TrainingResult::Started; }

        FUNCTION( Watch = "Training.Busy", Tooltip = "Whether a drill is in progress" )
        bool isTraining() const { return _drill.empty() == false; }
        FUNCTION( Watch = "Training.Fatigue", Tooltip = "Fatigue of the trainee" )
        int32 getFatigue() const { return static_cast<int32>( _fatigue ); }
        FUNCTION( Watch = "Training.Rank", Tooltip = "Training rank" )
        int32 getRank() const { return _rank; }
        FUNCTION( Watch = "Training.Completed", Tooltip = "Drills finished, including failed trials" )
        int32 getCompletedCount() const { return _completedCount; }
        FUNCTION( Watch = "Training.Passed", Tooltip = "Whether the last finished drill was rewarded" )
        bool isLastPassed() const { return _bLastPassed == SW_TRUE; }
        FUNCTION( Watch = "Training.HitsTaken", Tooltip = "Sparring hits taken during the current or last drill" )
        int32 getSparHits() const { return _sparHits; }
        FUNCTION( Watch = "Training.OfflineCompleted", Tooltip = "Drills finished while the game was closed, at the last restore" )
        int32 getOfflineCompletedCount() const { return _offlineCompletedCount; }

        /** @brief `ComponentStateCodec` 계약입니다. */
        SW_DECLARE_STATE_IO_OR_REVERT();

    private:
        friend struct TrainingComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        const TrainingDrillDef* findDrill( const hashed_string& drillID ) const;
        TrainingDummyComponent* findTrialDummy( const TrainingDrillDef& drill ) const;
        bool                    isTrainerNear( const TrainingDrillDef& drill ) const;
        void                    complete( const TrainingDrillDef& drill );
        /** @brief 시간이 다 된 과정을 끝내고(반복이면 다시 시작) 보상을 줍니다. 틱 뒤에 부릅니다. */
        void finishDrill();
        void onSaveGameLoaded( const SaveGameLoadedEvent& event );
        /**
         * @brief 게임을 끈 동안의 방치 수련입니다. @p away 를 상한(`_offlineCap`)까지 진행해 끝난 과정의 보상을 주고, 반복이면 비용 · 피로가 되는 동안 다시 시작합니다.
         * @details 시험 과정은 표적 기록이 있어야 해 진행하지 않습니다. 남은 시간은 쉬며 피로를 뺍니다.
         */
        void advanceOffline( Duration away );

    private:
        PROPERTY( Category = "Training", DisplayName = "Drills" )
        vector<TrainingDrillDef> _drills{};
        PROPERTY( Category = "Training", DisplayName = "Fatigue Recovery Per Second", Tooltip = "Fatigue removed per second while not training", Min = 0.0 )
        float32 _recoveryPerSecond{ 1.0f };
        PROPERTY( Category = "Training", DisplayName = "Offline Cap", Tooltip = "Longest closed-game time that counts for idle training", Min = 0.0, Units = s )
        Duration _offlineCap{ Duration::fromSeconds( 8 * 60 * 60 ) };

        PROPERTY( RuntimeState )
        hashed_string _drill{};
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _elapsed{ 0.0f };
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _fatigue{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _rank{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _completedCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _sparHits{ 0 };
        PROPERTY( Transient )
        int32 _offlineCompletedCount{ 0 };
        PROPERTY( Transient )
        Subscription _saveLoadedSubscription{};
        PROPERTY( Category = "Training", DisplayName = "Repeat", Tooltip = "Restart the finished drill while it can be paid and fatigue allows (idle training)" )
        uint8 _bRepeat : 1;
        PROPERTY( RuntimeState )
        uint8 _bLastPassed : 1;
    };
} // namespace sw
