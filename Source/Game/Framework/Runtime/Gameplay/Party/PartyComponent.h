/**
 * @file PartyComponent.h
 * @brief 플레이어 한 명의 편성(동료 · 펫)입니다. 조종자(또는 플레이어 상태) 오브젝트에 다른 플레이어 상태 컴포넌트와 함께 둡니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AbilityEffectDef;
    struct QuestDef;

    /** @brief 편성 대상의 종류입니다. */
    ENUM()
    enum class PartyMemberKind : uint8
    {
        Companion = 0, ///< 함께 싸우는 동료
        Pet,           ///< 따라다니며 줍고 주인에게 효과를 거는 펫(싸우지 않는다)
        Count,
    };

    /** @brief 일원에게 내린 명령입니다. 바꾸는 차례(`PartyComponent::cycleOrder`)는 값의 차례다. */
    ENUM()
    enum class PartyOrder : uint8
    {
        Follow = 0, ///< 곁을 따르며 가까운 적만 친다
        Attack,     ///< 거리와 상관없이 적을 친다
        Wait,       ///< 그 자리에서 기다린다
        Count,
    };

    /** @brief 명령 바꾸기의 다음 명령입니다(값의 차례, 끝이면 처음). */
    inline PartyOrder computeNextPartyOrder( PartyOrder order )
    {
        return static_cast<PartyOrder>( ( static_cast<uint32>( order ) + 1u ) % static_cast<uint32>( PartyOrder::Count ) );
    }

    /** @brief 영입 결과입니다. */
    enum class PartyResult : uint8
    {
        Joined = 0,      ///< 편성에 들었다
        Reserved,        ///< 영입했지만 편성 칸이 차 대기한다
        Unknown,         ///< 정의에 없는 id
        AlreadyMember,   ///< 이미 일원이다
        ConditionFailed, ///< 영입 조건(`_recruitWhen`)이 거짓이거나 이탈 조건(`_leaveWhen`)이 참
        QuestRequired,   ///< 선행 퀘스트(`_recruitQuest`)를 아직 끝내지 않았다. 실패했어도 재도전할 수 있다
        QuestLost,       ///< 선행 퀘스트에 실패했고 재도전할 수 없어 영영 영입할 수 없다
        Count,
    };

    /** @brief 영입할 수 있는 동료 · 펫 하나의 씬 데이터입니다. */
    REFLECT()
    struct SW_GAME_API PartyMemberDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        PartyMemberKind _kind{ PartyMemberKind::Companion };
        PROPERTY( Tooltip = "Condition to recruit (flag names, reputation(x), questDone(x)); empty is always", Meta = "NotLocalizable" )
        string _recruitWhen{};
        PROPERTY( Tooltip = "While true the member leaves the party; empty is never", Meta = "NotLocalizable" )
        string _leaveWhen{};
        PROPERTY( Tooltip = "Quest to complete before this member can be recruited; failing it follows the quest retry policy" )
        CatalogKey<QuestDef> _recruitQuest{};
        PROPERTY( Tooltip = "Body spawned by the game mode" )
        AssetRef<PrefabAsset> _bodyPrefab;
        PROPERTY( Tooltip = "AI controller that possesses the body" )
        AssetRef<PrefabAsset> _aiPrefab;
        PROPERTY( Tooltip = "Effect the member keeps on its owner (give it a short duration: it is applied again while the member is out)" )
        CatalogKey<AbilityEffectDef> _buffEffect{};
        PROPERTY( Tooltip = "Condition for the co-op skill (reputationTier(x) >= n); empty is always", Meta = "NotLocalizable" )
        string _coopWhen{};
        PROPERTY( Tooltip = "Co-op skill effect kept on the owner while the member is out and the co-op condition holds (short duration, grants abilities)" )
        CatalogKey<AbilityEffectDef> _coopEffect{};
    };

    /** @brief 영입한 일원 하나의 상태입니다. 세이브에 실립니다. */
    REFLECT()
    struct SW_GAME_API PartyMember
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        PartyOrder _order{ PartyOrder::Follow };
        PROPERTY()
        bool _bActive{ true }; ///< 편성에 들었다(게임 모드가 몸을 세운다)
        PROPERTY()
        bool _bPosted{ false }; ///< `Wait` 명령에 갈 자리가 있다(`sendTo`)
        PROPERTY()
        float3 _post{}; ///< 갈 자리(절대 좌표 — 월드 원점이 옮겨져도 같은 곳)
        PROPERTY( Transient )
        GameObjectHandle _attackTarget{}; ///< `Attack` 명령이 지목한 대상(`orderAttack`). 비면 지목 없는 공격. 실행 핸들이라 `PartyComponent::serializeState` 가 오브젝트 id 로 싣는다
        PROPERTY()
        vector<uint8> _growthState{}; ///< 몸을 걷을 때 받아 둔 성장(`CharacterGrowthComponent` 상태 바이트). 다시 세운 몸에 입힌다
        PROPERTY()
        vector<uint8> _equipmentState{}; ///< 몸을 걷을 때 받아 둔 장비(`CharacterEquipmentComponent` 상태 바이트)
    };

    /** @brief 편성을 바꾸는 요청의 종류입니다. */
    ENUM()
    enum class PartyCommandKind : uint8
    {
        Recruit = 0, ///< `_memberID` 영입
        RecruitNext, ///< 정의 차례에서 첫 영입 가능 일원
        Dismiss,     ///< `_memberID` 내보내기
        SetActive,   ///< `_memberID` 를 편성에 넣거나(`_bValue`) 뺀다
        CycleOrder,  ///< `_memberID`(비면 모두)의 명령을 다음 것으로
        SendTo,      ///< `_memberID`(비면 모두)를 `_point` 로
        Count,
    };

    /** @brief 편성 요청 하나입니다. 입력 · 넷 메시지가 같은 값을 만들어 `PartyComponent::submit` · `execute` 로 넘긴다. 누구의 편성인지는 싣지 않는다(받는 쪽이 요청자에서 정한다). */
    struct PartyCommand
    {
        optional<PartyCommandKind> _kind{}; ///< 비면 종류를 정하지 않은 요청이다(`execute` 가 거절한다)
        bool                       _bValue{ false };
        hashed_string              _memberID{};
        float3                     _point{}; ///< 절대 좌표(`SendTo`)
    };

    /**
     * @class PartyComponent
     * @brief 영입 · 이탈 · 편성 칸 · 명령의 정본입니다. 몸을 세우는 일은 게임 모드(디렉터)가 이 목록을 보고 한다.
     * @details 일원 목록은 `PROPERTY( RuntimeState )` 칸이라 게임 상태 스냅샷(세이브 · 리플레이의 바이트)에 실린다. 몸 · 조종자는 파생 오브젝트라 디렉터가 세운다.
     *          조건은 `ConditionExpr` 글이고, 평판(`reputation`) · 퀘스트(`questDone`)는 같은 오브젝트의 형제 컴포넌트를 읽는다.
     */
    REFLECT( Category = "Framework", DisplayName = "Party", Tooltip = "One player's companions and pets, on the controller or player state object" )
    class SW_GAME_API PartyComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( PartyComponent );

        /** @brief 일원 목록을 코덱 상태 바이트로만 싣습니다(`io.reflected`). */
        static constexpr bool kStateBytesRoot = true;
        /** @brief 평판이 날짜 감쇠를 한 뒤(`PostPhysics`)에 함께 지낸 호감을 더합니다. */
        static constexpr TickGroup kTickGroup = TickGroup::PostPhysics;
        /** @brief `SendTo` 가 받는 절대 좌표 성분의 한계(m). 벗어나거나 유한하지 않으면 거절합니다. */
        static constexpr float32 kMaxPointCoordinate = 100000.0f;
        /** @brief 보내지 못하고 쌓아 두는 요청 수의 한계(클라이언트 월드). */
        static constexpr uint32 kMaxOutgoingCommand = 32;

        explicit PartyComponent( GameObject& owner );
        ~PartyComponent() override = default;

        /** @brief 조건 글을 컴파일합니다. 틀린 글은 오류 로그를 남기고 그 일원은 영입할 수 없습니다. */
        void onBeginPlay() override;
        /** @brief 날이 바뀌면 편성에 든 일원과의 호감 활동을 하고, 이탈 조건이 참인 일원이 있으면 틱 뒤에 내보냅니다. */
        void onTick( TickContext& context ) override;

        /** @brief @p id 를 영입합니다. 편성 칸(`_maxActive`, 동료만 센다)이 차면 대기로 듭니다. 게임 스레드에서 부른다. */
        PartyResult recruit( const hashed_string& id );
        /** @brief 지목 공격(핑): 모두 `Attack` 으로 바꾸고 @p target 을 노리게 합니다. 대상이 사라지면 동료는 주인을 따라갑니다. */
        void orderAttack( const GameObjectHandle& target );
        /** @brief 따라와(핑): 모두 `Follow` 로 바꿉니다. */
        void orderFollow();
        /** @brief @p id 를 내보냅니다. 일원이 아니면 false. */
        [[nodiscard]] bool dismiss( const hashed_string& id );
        /** @brief @p id 를 편성에 넣거나 뺍니다. 일원이 아니거나 칸이 차 넣지 못하면 false. */
        [[nodiscard]] bool setMemberActive( const hashed_string& id, bool bActive );
        /** @brief 개발 명령 `party.activate <object> <id>` — 대기 중인 일원을 편성에 넣습니다. */
        FUNCTION( DevCommand = "party.activate", Tooltip = "Put a member into the active party" )
        bool activateByName( const hashed_string& id ) { return setMemberActive( id, true ); }
        /** @brief 개발 명령 `party.deactivate <object> <id>` — 일원을 편성에서 빼 대기시킵니다. */
        FUNCTION( DevCommand = "party.deactivate", Tooltip = "Move a member out of the active party" )
        bool deactivateByName( const hashed_string& id ) { return setMemberActive( id, false ); }
        /** @brief 모두의 명령을 다음 것(따라와 → 공격 → 대기)으로 바꿉니다. 첫 일원의 명령이 기준이다. */
        FUNCTION( DevCommand = "party.cycle", Tooltip = "Cycle the order of the members: follow, attack, wait" )
        void cycleOrder();
        /** @brief 일원 @p id 의 명령만 다음 것으로 바꿉니다. 일원이 아니면 false. */
        FUNCTION( DevCommand = "party.cyclemember", Tooltip = "Cycle the order of one member" )
        bool cycleMemberOrder( const hashed_string& id );
        /** @brief @p id(비면 모두)를 절대 좌표 @p point 로 보냅니다(하프라이프 2 의 분대 이동 명령). 명령은 대기이고, 가서 기다립니다. `cycleOrder` 가 거둡니다. */
        void sendTo( const float3& point, const hashed_string& id = hashed_string{} );
        /** @brief 요청 하나를 검증하고 편성에 적용합니다. 권위가 있는 쪽이 부른다. 모르는 종류 · 일원, 유한하지 않은 좌표는 거절합니다. */
        [[nodiscard]] bool execute( const PartyCommand& command );
        /**
         * @brief 플레이어가 낸 요청의 입구입니다. 이 월드가 정하면(`GameplayAuthority::Server`) 바로 `execute` 하고, 넷 클라이언트면 보낼 목록에 쌓습니다.
         * @return 적용했거나 쌓았으면 true 입니다.
         */
        bool submit( const PartyCommand& command );
        /** @brief `submit` 이 쌓은 요청을 @p outListCommand 뒤에 옮기고 비웁니다(넷 세션). */
        void takeOutgoingCommands( vector<PartyCommand>& outListCommand );
        /** @brief 서버가 보낸 일원 목록으로 바꿉니다. 정의에 없는 id 는 버립니다(넷 세션). */
        void applyReplicatedMembers( const vector<PartyMember>& listMember );
        /** @brief 이름이 @p name 인 일원 정의입니다. 받은 글을 `hashed_string` 으로 만들지 않고 견줍니다(이름 표가 바깥 입력으로 늘지 않게). */
        const PartyMemberDef* findDefinitionByName( string_view name ) const;
        /** @brief 편성에 든 일원 @p id 인지입니다. */
        FUNCTION( Watch = "Party.Active", Tooltip = "Whether the member named by key is out" )
        bool isMemberActive( const hashed_string& id ) const;
        /** @brief 걷는 몸 @p body 의 성장 · 장비를 일원 @p id 에 받아 둡니다. */
        void storeBody( const hashed_string& id, const GameObject& body );
        /** @brief 일원 @p id 가 받아 둔 성장 · 장비를 새 몸 @p body 에 입힙니다(시작 전에 부른다). */
        void restoreBody( const hashed_string& id, GameObject& body ) const;
        /** @brief 정의 차례에서 첫 번째로 영입할 수 있는 일원을 영입합니다. 없으면 false. */
        FUNCTION( DevCommand = "party.invite", Tooltip = "Recruit the first member definition whose condition holds" )
        bool recruitNext();
        /** @brief 개발 명령 `party.recruit <object> <id>` — 편성에 들거나 대기로 들면 true. */
        FUNCTION( DevCommand = "party.recruit", Tooltip = "Recruit a member by id" )
        bool recruitByName( const hashed_string& id );
        FUNCTION( DevCommand = "party.dismiss", Tooltip = "Dismiss a member by id" )
        bool dismissByName( const hashed_string& id ) { return dismiss( id ); }
        /** @brief 이탈 조건이 참인 일원을 내보냅니다. 내보낸 수를 돌려줍니다. */
        int32 evaluateLeave();
        /**
         * @brief 편성에 든 일원마다 일원 id 와 같은 세력의 `together` 활동을 @p day 날에 합니다(Dragon Age 의 동행 승인처럼 함께 다니면 쌓인다).
         * @details 평판 컴포넌트가 없거나 그 일원의 세력 · 활동이 데이터에 없으면 아무것도 하지 않습니다. 게임 스레드나, 이 오브젝트를 읽는 컴포넌트가 돌지 않는 틱 그룹의 디렉터가 부릅니다.
         *          날은 월드 시계의 날이고, 시계가 없는 판(아레나)은 함께 싸운 웨이브 번호입니다.
         */
        void recordSharedActivity( int32 day );
        /** @brief 일원 @p id 의 협동 기술 조건(`_coopWhen`)이 지금 참인지입니다. 모르는 id 와 틀린 조건 글은 false 입니다. */
        bool isCoopReady( const hashed_string& id ) const;

        const PartyMemberDef*      findDefinition( const hashed_string& id ) const;
        const PartyMember*         findMember( const hashed_string& id ) const;
        const vector<PartyMember>& getMembers() const { return _listMember; }

        FUNCTION( Watch = "Party.ActiveCount", Tooltip = "Members that are out (companions and pets)" )
        int32 getActiveCount() const;
        FUNCTION( Watch = "Party.MemberCount", Tooltip = "Recruited members including reserves" )
        int32 getMemberCount() const { return static_cast<int32>( _listMember.size() ); }
        FUNCTION( Watch = "Party.Order", Tooltip = "PartyOrder of the member named by key; no value when not a member" )
        optional<PartyOrder> findOrder( const hashed_string& id ) const;

        /** @brief `ComponentStateCodec` 계약입니다 — 일원 목록을 씁니다. */
        SW_DECLARE_STATE_IO_OR_REVERT();

    private:
        /** @brief 정의 하나의 컴파일한 조건입니다. */
        struct CompiledRule
        {
            ConditionExpr _recruitCondition{};
            ConditionExpr _leaveCondition{};
            ConditionExpr _coopCondition{};
            bool          _bValid{ false };
        };

        PartyMember* findMutableMember( const hashed_string& id );
        /** @brief 정의 @p id 의 컴파일한 조건입니다. 정의나 조건이 없으면 nullptr 입니다. */
        const CompiledRule* findRule( const hashed_string& id ) const;
        /** @brief @p expr 를 이 플레이어의 문맥(플래그 · 평판 · 퀘스트)으로 평가합니다. */
        bool  evaluateRule( const ConditionExpr& expr ) const;
        bool  isLeaving( const PartyMember& member ) const;
        int32 countActiveKind( PartyMemberKind kind ) const;
        bool  hasAuthority() const;

    private:
        PROPERTY( Category = "Party", DisplayName = "Members", Tooltip = "Companions and pets this player can recruit" )
        vector<PartyMemberDef> _listDefinition{};
        PROPERTY( Category = "Party", DisplayName = "Max Active Companions", Tooltip = "Companions that can be out at once (pets are not counted)", Min = 0 )
        int32 _maxActive{ 2 };
        PROPERTY( Category = "Party", DisplayName = "Max Active Pets", Tooltip = "Pets that can be summoned at once; summoning another one sends the first one back", Min = 0 )
        int32 _maxActivePet{ 1 };
        PROPERTY( Transient )
        vector<PartyCommand> _listOutgoing{}; ///< 넷 클라이언트가 보낼 요청
        PROPERTY( RuntimeState )
        vector<PartyMember> _listMember{};
        PROPERTY( Transient )
        vector<CompiledRule> _listRule{}; ///< `_listDefinition` 과 같은 차례(`onBeginPlay`)
    };
} // namespace sw
