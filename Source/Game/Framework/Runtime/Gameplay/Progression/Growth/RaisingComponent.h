/**
 * @file RaisingComponent.h
 * @brief 시간을 들여 키우는 대상(캐릭터 · 동료 · 펫 · 생물) 하나의 육성입니다. 경험치 · 스킬 성장(`CharacterGrowthComponent`) 위에 얹는 층입니다.
 * @details 하루 일정 칸, 훈련 · 돌봄 · 먹이 선택, 피로 · 기분에 따른 실패 · 부상, 성장 방향에 따른 분기(진화 · 전직), 세대 계승을 씬 데이터로 정합니다.
 *          능력치 id 가 같은 오브젝트의 어트리뷰트(`AbilitySystemComponent`) 이름과 같으면 기른 만큼이 그 base 값에도 얹힙니다(타고난 값 + 기른 값).
 *          시간은 게임 시계(`GameStateComponent` 의 날 바꿈)를 따릅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Gameplay/Behavior/FlagName.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ItemDef;
    class ValidationContext;

    /** @brief 활동 한 번의 결과입니다. */
    ENUM()
    enum class RaisingResult : uint8
    {
        Done = 0,        ///< 성공했다
        Failed,          ///< 피로 · 기분 때문에 실패했다(칸과 피로는 쓴다)
        Injured,         ///< 실패하며 다쳐 며칠 쉰다
        UnknownActivity, ///< 정의에 없는 활동
        NoSlot,          ///< 오늘 일정 칸을 다 썼다
        Resting,         ///< 다쳐서 피로가 드는 활동은 못 한다
        ConditionFailed, ///< 활동 조건(`_requires`)이 거짓
        NoMaterial,      ///< 먹이 · 재료(`_cost`)가 같은 오브젝트의 인벤토리에 없다
        Count,
    };

    /** @brief 활동이 올리는 능력치 하나입니다. */
    REFLECT()
    struct SW_GAME_API RaisingGain
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _statID{}; ///< `_stat` 은 Windows CRT 매크로다
        PROPERTY()
        int32 _amount{ 0 };
    };

    /** @brief 일정 칸 하나를 쓰는 활동(훈련 · 일 · 돌봄 · 먹이 · 휴식) 하나의 씬 데이터입니다. */
    REFLECT()
    struct SW_GAME_API RaisingActivityDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Tooltip = "Fatigue added (negative rests)" )
        int32 _fatigue{ 0 };
        PROPERTY( Tooltip = "Mood added on success" )
        int32 _mood{ 0 };
        PROPERTY( Min = 0, Tooltip = "Experience given to the Character Growth component on the same object" )
        int32 _experience{ 0 };
        PROPERTY( Tooltip = "Bond activity performed with this subject on the Reputation component of the same object; empty is none" )
        hashed_string _bondActivity{};
        PROPERTY( Tooltip = "Item consumed from the Inventory component on the same object (food, material); empty is free" )
        CatalogKey<ItemDef> _cost{};
        PROPERTY( Tooltip = "Condition to choose the activity (flags, raisingStat(x), reputation(x)); empty is always" )
        string _requires{};
        PROPERTY()
        vector<RaisingGain> _listGain{};
    };

    /** @brief 성장 방향에 따라 갈리는 형태(진화 · 전직 · 엔딩) 하나입니다. 앞에 적은 것이 먼저입니다. */
    REFLECT()
    struct SW_GAME_API RaisingFormDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _form{};
        PROPERTY( Tooltip = "Form this branches from; empty is the starting form" )
        hashed_string _fromForm{};
        PROPERTY( Required, Tooltip = "Condition (raisingStat(x) >= n, reputation(x), flags)", Meta = "NotLocalizable" )
        string _when{};
        PROPERTY( FlagUse = "Set", Tooltip = "Progress flag set when reached (opens events and endings); empty is none" )
        FlagName _flag{};
    };

    /** @brief 능력치 하나의 값입니다. 세이브에 실립니다. */
    REFLECT()
    struct SW_GAME_API RaisingStatValue
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _statID{};
        PROPERTY()
        int32 _value{ 0 };
    };

    /** @brief 클라이언트가 서버에 내는 육성 요청입니다. 서버는 받은 글을 제 정의와 견줘 쓰고 `hashed_string` 으로 새로 만들지 않습니다. */
    REFLECT()
    struct SW_GAME_API RaisingNetRequest
    {
        REFLECT_BODY();

        static constexpr uint32 kMaxNameLength = 64; ///< 활동 · 능력치 · 형태 id 글의 바이트

        PROPERTY( MaxCount = RaisingNetRequest::kMaxNameLength )
        string _activityName{}; ///< 계승 요청이면 비었다
        PROPERTY()
        bool _bInherit{ false };
    };

    /** @brief 선 위의 능력치 하나입니다. */
    REFLECT()
    struct SW_GAME_API RaisingNetStat
    {
        REFLECT_BODY();

        PROPERTY( MaxCount = RaisingNetRequest::kMaxNameLength )
        string _statName{};
        PROPERTY()
        int32 _value{ 0 };

        bool operator==( const RaisingNetStat& other ) const { return _value == other._value && _statName == other._statName; }
    };

    /** @brief 서버가 그 자리의 클라이언트에 보내는 육성 상태입니다. */
    REFLECT()
    struct SW_GAME_API RaisingNetState
    {
        REFLECT_BODY();

        /** @brief 대상 하나의 능력치 가짓수 상한. `RaisingComponent` 가 지녀 넘는 것을 만들지 않으므로 복제는 전부를 싣습니다. */
        static constexpr uint32 kMaxStat = 32;

        PROPERTY( MaxCount = RaisingNetState::kMaxStat )
        vector<RaisingNetStat> _listStat{};
        PROPERTY( MaxCount = RaisingNetRequest::kMaxNameLength )
        string _formName{};
        PROPERTY( Min = 0, Max = 100 )
        int32 _fatigue{ 0 };
        PROPERTY( Min = 0, Max = 100 )
        int32 _mood{ 0 };
        PROPERTY()
        int32 _usedSlots{ 0 };
        PROPERTY()
        int32 _restDays{ 0 };
        PROPERTY()
        int32 _generation{ 0 };
        PROPERTY()
        int32 _bond{ 0 }; ///< 평판의 유대 값. `_bHasBond` 가 거짓이면 쓰지 않는다
        PROPERTY()
        bool _bHasBond{ false }; ///< 서버의 플레이어에 열린 평판이 있다

        bool operator==( const RaisingNetState& other ) const;
    };

    /**
     * @class RaisingComponent
     * @brief 육성 대상 하나의 상태와 규칙입니다. 유대 · 조건의 평판은 같은 오브젝트의 `ReputationComponent` 를, 경험치는 `CharacterGrowthComponent` 를 씁니다.
     * @details 실패 확률(%)은 피로가 `kSafeFatigue` 를 넘은 만큼과 기분이 `kLowMood` 에 모자란 만큼의 합입니다(프린세스 메이커 · 우마무스메의 컨디션).
     *          주사위는 씨앗과 굴린 횟수로 정해 세이브를 다시 읽어도 같은 결과입니다(세이브 스컴 방지).
     *          넷 월드에서는 서버만 판정한다. 클라이언트의 `submitActivity` · `submitInherit` 는 요청을 쌓고, 협동 자리의 복제(`PartyNetSessionComponent`)가 서버에 보내고 상태를 돌려준다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Raising", Tooltip = "Raise one character, companion, pet or creature over game days", ReadValidate = validateRead )
    class SW_GAME_API RaisingComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( RaisingComponent );

        static constexpr bool      kStateBytesRoot     = true;
        static constexpr TickGroup kTickGroup          = TickGroup::PostPhysics;
        static constexpr int32     kMaxFatigue         = 100;
        static constexpr int32     kSafeFatigue        = 50;
        static constexpr int32     kMaxMood            = 100;
        static constexpr int32     kLowMood            = 30;
        static constexpr int32     kStartMood          = 50;
        static constexpr int32     kParentCount        = 2;
        static constexpr int32     kFailureMood        = 10; ///< 실패하면 떨어지는 기분
        static constexpr int32     kInjuryDays         = 2;  ///< 피로가 끝까지 찬 채 실패하면 쉬는 날
        static constexpr uint32    kMaxOutgoingRequest = 16; ///< 보내지 못하고 쌓아 두는 요청 수

        explicit RaisingComponent( GameObject& owner );
        ~RaisingComponent() override = default;

        /** @brief 조건 글을 컴파일합니다. 틀린 글은 오류 로그를 남기고 그 활동 · 형태는 쓸 수 없습니다. */
        void onBeginPlay() override;
        /** @brief 날이 바뀌면 `advanceDay` 를 합니다. 넷 클라이언트는 서버가 보낸 상태를 쓰므로 하지 않습니다. */
        void onTick( TickContext& context ) override;

        /** @brief 일정(부상 · 남은 칸)이 @p activity 를 허락하면 `Done`, 아니면 `Resting` · `NoSlot` 입니다. 조건 · 재료는 `perform` 이 봅니다. */
        RaisingResult findScheduleResult( const RaisingActivityDef& activity ) const;
        /** @brief 일정 칸 하나를 써 활동합니다. 게임 스레드에서 부릅니다. */
        RaisingResult perform( const hashed_string& activityID );

        /** @brief 활동 @p activityID 를 청합니다. 서버(혼자 하는 판 포함)는 바로 하고 성공했으면 true, 넷 클라이언트는 요청을 쌓고 true 입니다(결과는 돌아온 상태로 보인다). */
        FUNCTION( DevCommand = "raise.perform", Tooltip = "Spend a schedule slot on an activity" )
        bool submitActivity( const hashed_string& activityID );
        /** @brief 씬 데이터의 상대(`_inheritPartner`)와 계승을 청합니다. 판정하는 곳은 `submitActivity` 와 같습니다. */
        bool submitInherit();
        /** @brief 서버: 자리의 연결이 보낸 요청을 합니다. 정의에 없는 활동이면 false 입니다. */
        bool executeRequest( const RaisingNetRequest& request );
        /** @brief 클라이언트: 쌓인 요청을 @p outListRequest 뒤에 옮깁니다. */
        void takeOutgoing( vector<RaisingNetRequest>& outListRequest );
        /** @brief 서버: 클라이언트에 보낼 지금 상태입니다. */
        RaisingNetState makeNetState() const;
        /** @brief 클라이언트: 서버의 상태로 바꿉니다. 어트리뷰트 · 유대도 맞춥니다(형태 플래그는 서버만 쓴다). */
        void applyNetState( const RaisingNetState& state );
        /** @brief @p leader 와 같은 정의(활동 · 형태 · 규칙 값)로 엽니다. 기른 상태는 옮기지 않습니다. 접속이 세운 플레이어의 것을 열 때 씁니다. */
        void initializeLike( const RaisingComponent& leader );

        /** @brief 개발 명령 `raise.inherit <object> <partner object>` — 다음 세대로 바꿉니다. 상대에 육성 컴포넌트가 없으면 false. */
        FUNCTION( DevCommand = "raise.inherit", Tooltip = "Start the next generation from this subject and a partner" )
        bool inheritByName( const hashed_string& partnerObjectName );

        FUNCTION( Watch = "Raising.Stat", Tooltip = "Value of the raising stat named by key" )
        int32 findStat( const hashed_string& statID ) const;
        FUNCTION( Watch = "Raising.Fatigue", Tooltip = "Fatigue of the raised subject" )
        int32 getFatigue() const { return _fatigue; }

        int32                           getMood() const { return _mood; }
        int32                           getSlotsLeft() const { return _slotsPerDay - _usedSlots; }
        const vector<RaisingStatValue>& getStats() const { return _listStat; }
        int32                           getRestDays() const { return _restDays; }
        const hashed_string&            getForm() const { return _form; }
        /** @brief 씬에 적힌 활동 목록입니다(적힌 차례). */
        const vector<RaisingActivityDef>& getActivities() const { return _listActivity; }

        /** @brief `ComponentStateCodec` 계약입니다. */
        SW_DECLARE_STATE_IO( StateReadMode::OrRevert );

        /** @brief 읽기 검사 — 활동이 올리는 능력치 가짓수가 `RaisingNetState::kMaxStat` 을 넘는 데이터를 거절합니다. */
        void validateRead( ValidationContext& context ) const;

    private:
        bool hasAuthority() const;
        /** @brief 활동 · 형태의 조건 글을 컴파일합니다. */
        void compileRules();
        /** @brief 형태 @p formDef 에 이른 진행 깃발을 세웁니다. */
        void markForm( const RaisingFormDef& formDef );
        /** @brief 지금 상태로 @p expr 를 평가합니다. */
        bool evaluateRule( const ConditionExpr& expr ) const;
        /** @brief 지금 형태에서 갈라지는 첫 번째 참인 형태로 바꿉니다. 한 번에 한 단계입니다. */
        void advanceForm();
        /** @brief [0, @p bound) 의 다음 주사위입니다. */
        int32 rollNext( int32 bound );
        void  addStat( const hashed_string& statID, int32 amount );
        /** @brief 같은 오브젝트에 이름이 @p statID 인 어트리뷰트가 있으면 base 값에 @p delta 를 더합니다. */
        void applyToAttribute( const hashed_string& statID, int32 delta );
        /** @brief 하루를 넘깁니다. 칸이 비고 피로가 줄며 부상 일수가 하나 줍니다. */
        FUNCTION( TestCallable )
        void advanceDay();
        /**
         * @brief 이 대상과 @p partner 의 능력치를 물려받은 다음 세대로 바꿉니다(몬스터 랜처 · 우마무스메의 계승).
         * @details 능력치는 두 부모 평균의 `_inheritPercent` % 에 0 ~ `_inheritSpread` 를 더한 값이고, 형태 · 피로 · 일정은 처음으로 돌아갑니다.
         * @return 두 부모의 능력치를 합친 가짓수가 `RaisingNetState::kMaxStat` 을 넘으면 아무것도 바꾸지 않고 false 입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool inheritFrom( const RaisingComponent& partner );

    private:
        PROPERTY( Category = "Raising", DisplayName = "Activities" )
        vector<RaisingActivityDef> _listActivity{};
        PROPERTY( Category = "Raising", DisplayName = "Forms" )
        vector<RaisingFormDef> _listForm{};
        PROPERTY( Category = "Raising", DisplayName = "Subject", Tooltip = "Faction id of this subject in the Reputation component (its bond)" )
        hashed_string _bondID{};
        PROPERTY( Category = "Raising", DisplayName = "Slots Per Day", Min = 1 )
        int32 _slotsPerDay{ 2 };
        PROPERTY( Category = "Raising", DisplayName = "Fatigue Recovery Per Day", Min = 0 )
        int32 _recoveryPerDay{ 30 };
        PROPERTY( Category = "Raising", DisplayName = "Inherit Percent", Min = 0, Max = 100 )
        int32 _inheritPercent{ 50 };
        PROPERTY( Category = "Raising", DisplayName = "Inherit Spread", Min = 0 )
        int32 _inheritSpread{ 2 };
        PROPERTY( Category = "Raising", DisplayName = "Seed" )
        uint32 _seed{ 1 };
        PROPERTY( Category = "Raising", DisplayName = "Inherit Partner", Tooltip = "Object whose raising subject is the other parent of the next generation; empty is none" )
        hashed_string _inheritPartner{};

        PROPERTY( RuntimeState, Min = 0, Max = 100 )
        int32 _fatigue{ 0 };
        PROPERTY( RuntimeState, MaxCount = RaisingNetState::kMaxStat )
        vector<RaisingStatValue> _listStat{};
        PROPERTY( RuntimeState )
        hashed_string _form{};
        PROPERTY( RuntimeState, Min = 0, Max = 100 )
        int32 _mood{ kStartMood };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _usedSlots{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _restDays{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _day{ 0 }; ///< 지난 날 수(시계가 없는 씬에서는 `advanceDay` 를 부른 수)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _generation{ 0 };
        PROPERTY( RuntimeState )
        uint32 _rollCount{ 0 };

        PROPERTY( NoSave )
        vector<ConditionExpr> _listActivityRule{}; ///< `_listActivity` 와 같은 차례(`onBeginPlay`)
        PROPERTY( NoSave )
        vector<ConditionExpr> _listFormRule{}; ///< `_listForm` 과 같은 차례
        PROPERTY( NoSave )
        vector<uint8> _listActivityValid{};
        PROPERTY( NoSave )
        vector<uint8> _listFormValid{};
        PROPERTY( NoSave )
        vector<RaisingNetRequest> _listOutgoing{}; ///< 넷 클라이언트가 서버에 보낼 요청
    };
} // namespace sw
