/**
 * @file TameableComponent.h
 * @brief 길들일 수 있는 야생 생물입니다(몬스터 · 동물). 시도 · 먹이 주기 · 길든 뒤의 조종 편 바꾸기를 맡습니다.
 * @details 시도 · 먹이 · 명령은 상태를 정하는 월드(혼자 하는 판 · 서버)가 판정합니다. 접속한 클라이언트는 `TamerComponent` 의 버튼 의도만 보내고, 게임의 복제가 받은 상태를 `applyReplicated` 로 사본에 적습니다.
 *          길든 사실(`_bTamed` · 주인 · 호감 · 충성도)만 상태이고, 팀과 조종자는 거기서 다시 세운다(세이브를 읽은 뒤에도 같다). 규칙은 `TamingCatalog` 데이터입니다.
 *          보관 · 소환은 주인의 `TamingRosterComponent` 가 합니다.
 *          탈것은 같은 오브젝트의 `VehicleSeatComponent` 입니다. 야생은 아무도, 길든 뒤에는 주인만 앉고, 타고 있는 동안은 보관 · 진화하지 않습니다.
 *          성장은 같은 오브젝트의 `CharacterGrowthComponent` 이고, 진화 조건이 맞으면 대상 종의 프리팹으로 바꿔 세웁니다(보관 · 소환과 같은 기록).
 *          아이템 · 재료가 드는 분기는 저절로 일어나지 않고 보관함이 주인의 가방으로 치릅니다(`TamingRosterComponent::evolve`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/IDestroyHandler.h"

#include "Game/Framework/Runtime/Gameplay/Party/PartyComponent.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TamingCatalog.h"

#include "Foundation/Base/ComponentHandle.h"
#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ControllerComponent;
    struct DamageAppliedEvent;
    class GameObject;
    class GameObjectManager;
    struct float3;

    /**
     * @brief 접속한 클라이언트의 사본에 보이는 길든 상태입니다(`TameableComponent::applyReplicated`).
     * @details 복제 상태에 통째로 실린다. 레벨은 싣지 않는다. 같은 프리팹의 성장 곡선이 경험치에서 같은 레벨을 낸다.
     */
    REFLECT()
    struct SW_GAME_API TamedCreatureState
    {
        REFLECT_BODY();

        PROPERTY( Min = 0 )
        int64 _experience{ 0 }; ///< 누적 경험치
        PROPERTY( Min = 0.0, Max = 1.0, Step = 0.01 )
        float32 _healthRatio{ 1.0f };
        PROPERTY( Min = 0, Max = 100 )
        int32 _affinity{ 0 };
        PROPERTY( Min = 0, Max = 100 )
        int32 _loyalty{ 0 };
        PROPERTY()
        PartyOrder _order{ PartyOrder::Attack };
    };

    /**
     * @brief 길든 생물 하나를 다시 세울 값입니다(보관 · 진화). 오브젝트 핸들이 아니라 값이라 세이브에 그대로 실린다.
     * @details 보이는 상태와 나눈 것은 복제 상태에 든 구조체는 모든 칸이 실리기 때문이다(종 이름은 실을 수 없다).
     */
    REFLECT()
    struct SW_GAME_API TamedCreatureRecord : public TamedCreatureState
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _speciesID{};
        PROPERTY( Min = 0 )
        int32 _level{ 0 }; ///< 담을 때의 성장 레벨(성장이 없으면 0). 보관함의 진화 조건이 본다
        PROPERTY()
        EvolutionRecord _evolution{}; ///< 되돌리기 기록. 보관 · 소환 · 진화를 건너 남는다
        PROPERTY( NoSave )
        uint64 _receipt{ 0 }; ///< 담은 생물의 오브젝트 id. 되감기가 그 생물을 되살릴 때 이 기록을 찾아 지운다
    };

    /**
     * @class TameableComponent
     * @brief 생물 오브젝트에 하나 붙습니다. 체력은 같은 오브젝트의 `AbilitySystemComponent`, 먹이 · 도구는 길들이는 쪽의 가방(`IItemCollector::findForTarget`)을 봅니다.
     * @details 확률은 결정적 난수(`DeterministicRandom32`)이고 조건을 모두 통과한 시도만 한 번 굴립니다. 시도 · 먹이 · 명령은 게임 스레드, 틱 밖에서만 부른다(`TamerComponent` · 개발 명령).
     */
    REFLECT( Category = "Gameplay", DisplayName = "Tameable", Tooltip = "Wild creature that can be weakened, fed and tamed; once tamed it follows and fights for its owner" )
    class SW_GAME_API TameableComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( TameableComponent );

        explicit TameableComponent( GameObject& owner );
        ~TameableComponent() override = default;

        /** @brief @p tamer 가 길들이기를 시도합니다. 길들이면 true 입니다. 판정은 상태를 정하는 월드(혼자 하는 판 · 서버)만 합니다. */
        [[nodiscard]] bool tame( GameObject& tamer );
        /** @brief 길든 생물에게 주인 @p tamer 가 먹이를 주어 충성도를 올립니다. */
        [[nodiscard]] bool feed( GameObject& tamer );
        /** @brief 주인 @p tamer 가 명령을 다음 것(따라와 → 공격 → 대기)으로 바꿉니다. 남의 생물이거나 말을 듣지 않으면(`isObedient` 거짓) false 입니다. */
        [[nodiscard]] bool cycleOrder( const GameObject& tamer );

        /** @brief 개발 명령 — 이름의 오브젝트로 `tame` 을 부릅니다. 먹이 · 명령은 플레이어 입력(`TamerComponent`)만 있습니다. */
        [[nodiscard]] FUNCTION( DevCommand = "taming.tame", Tooltip = "Let the named object try to tame this creature (consumes food)" )
        bool tameByName( const hashed_string& tamerName );

        /** @brief 지금 상태의 기록입니다. 체력 비율은 부르는 쪽이 판정한 @p healthRatio 입니다. */
        TamedCreatureRecord makeRecord( float32 healthRatio ) const;
        /**
         * @brief 종 @p species 의 프리팹을 @p position 에 세우고 @p record 를 입힙니다. 게임 스레드, 틱 밖.
         * @details 프리팹이 생물을 세우지 못하거나 그 `TameableComponent` 의 종이 기록과 다르면 오류를 남기고 nullptr 입니다.
         */
        static GameObject* spawnFromRecord( GameObjectManager& manager, const TamingSpeciesDef& species, const TamedCreatureRecord& record, const GameObjectHandle& owner,
                                            const float3& position, const utf8* pName );
        /**
         * @brief 서버가 보낸 상태를 접속한 클라이언트의 사본에 적습니다. 같은 값을 프레임마다 불러도 됩니다. 게임 스레드, 틱 밖.
         * @details 사본은 조종자를 세우지 않고 판정하지 않는다(언리얼 시뮬레이티드 프록시의 `OnRep_` 자리). 경험치는 늘어난 만큼만 더하므로, 경험치가 줄어드는 다른 개체는 부르는 쪽이 사본을 새로 세운다.
         * @param tamer 이 월드에서 주인의 모습입니다. 주인이 보이지 않으면 빈 핸들입니다.
         */
        void applyReplicated( const GameObjectHandle& tamer, const TamedCreatureState& state, bool bTamed );
        FUNCTION( Watch = "Taming.Order", Tooltip = "PartyOrder of the tamed creature on target" )
        PartyOrder getOrder() const { return _order; }
        /** @brief 이 생물을 기록(보관)이나 새 몸(진화)으로 넘긴 뒤 조종자와 함께 지웁니다. @p undo 는 되감기가 넘긴 것을 거두는 일입니다. */
        void destroyAfterTransfer( GameObjectManager& manager, DestroyUndo undo );

        FUNCTION( Watch = "Taming.Tamed", Tooltip = "1 when the creature on target is tamed" )
        int32 getTamedValue() const { return _bTamed; }
        FUNCTION( Watch = "Taming.Affinity", Tooltip = "Affinity of the creature on target" )
        int32 getAffinity() const { return _affinity; }
        FUNCTION( Watch = "Taming.Loyalty", Tooltip = "Loyalty of the tamed creature on target" )
        int32 getLoyalty() const { return _loyalty; }
        FUNCTION( Watch = "Taming.Species", Tooltip = "Species id of the creature on target" )
        string describeSpecies() const { return string( _speciesID.c_str() ); }
        FUNCTION( Watch = "Taming.LastResult", Tooltip = "Result name of the last tame or feed on target" )
        string describeLastResult() const;
        /** @brief 지금 폰의 조종자가 이 컴포넌트가 세운 길든 조종자면 1 입니다. */
        FUNCTION( Watch = "Taming.Driven", Tooltip = "1 when the tamed controller drives the creature on target" )
        int32 getDrivenValue() const;

        bool                    isTamed() const { return _bTamed == SW_TRUE; }
        const GameObjectHandle& getTamer() const { return _tamer; }
        const hashed_string&    getSpeciesID() const { return _speciesID; }
        /** @brief 충성도가 종의 `fightLoyalty` 이상인 길든 생물이면 true 입니다. */
        bool isObedient() const;
        /** @brief @p tamer 가 종의 `reach` 안에 있으면 true 입니다. */
        [[nodiscard]] bool isWithinReach( const GameObject& tamer ) const;
        /** @brief 지금 체력 비율(0..1)입니다. 체력이 없으면 비어 있습니다. */
        [[nodiscard]] optional<float32> findHealthRatio() const;

        /** @brief 누가 타고 있으면 true 입니다. */
        bool isRidden() const;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

    protected:
        /** @brief 처치 경험치를 받으려고 "game" 채널의 피해 알림(`DamageAppliedEvent`)을 듣습니다. */
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;

    private:
        void onDamageApplied( const DamageAppliedEvent& event );
        /** @brief 다음 틱 뒤에 성장에 더할 경험치를 쌓습니다(성장 컴포넌트를 이벤트 처리 중에 부르지 않는다). */
        void queueExperience( int64 amount );
        /** @brief 길든 상태에서 팀 · 조종자 · 보관 전 체력을 다시 맞춥니다. 게임 스레드, 틱 밖. */
        void syncTamedState( GameObjectManager& manager );
        void syncTeam( const GameObjectManager& manager ) const;
        void syncController( GameObjectManager& manager );
        /** @brief 이 생물을 쥐도록 세운 조종자 오브젝트를 지웁니다. */
        void releaseControl( GameObjectManager& manager );
        /** @brief 상태를 정하는 월드에서 좌석을 주인에게만(야생이면 아무에게도) 내줍니다. */
        void reserveSeats();
        /** @brief 진화 조건이 맞으면 대상 종의 생물로 바꿔 세우고 이 오브젝트를 지웁니다. 바꿨으면 true 이고 그 뒤에는 멤버를 만지지 않는다. */
        bool evolveIfReady( GameObjectManager& manager );
        /** @brief 같은 오브젝트의 성장 레벨입니다. 성장 컴포넌트가 없으면 0 입니다. */
        int32 getGrowthLevel() const;
        /** @brief 쓰러진 순간 한 번 충성도를 깎고, 일어나면 다시 셀 준비를 합니다. */
        void applyDownPenalty();
        /** @brief 이 월드가 상태를 정하는 쪽(혼자 하는 판 · 서버)이면 true 입니다. */
        bool    hasAuthority() const;
        float32 computeDistance( const GameObject& tamer ) const;
        /** @brief 결과를 적고, 성공(길들임 · 먹임)이면 true 입니다. */
        bool finish( TamingResult result );
        /** @brief 기록을 다시 세운 생물에 입힙니다(시작 전에 불러도 된다). 체력 비율 · 경험치는 다음 틱 뒤에 적용합니다. */
        FUNCTION( TestCallable )
        void restoreTamed( const GameObjectHandle& owner, const TamedCreatureRecord& record );

    private:
        PROPERTY( Category = "Taming", DisplayName = "Catalog", Tooltip = "Taming rules (*.taming.xml)" )
        AssetRef<TamingCatalog> _catalogPath{};
        PROPERTY( Category = "Taming", DisplayName = "Species", Tooltip = "Species id in the catalog" )
        hashed_string _speciesID{};
        PROPERTY( Category = "Taming", DisplayName = "Seed", Min = 1, Tooltip = "Seed of the taming roll when the world has no server seed" )
        uint32 _seed{ 1 };

        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        GameObjectHandle _tamer{}; ///< 길들인 주인
        PROPERTY( RuntimeState, Min = 0 )
        int32 _affinity{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _loyalty{ 0 };
        PROPERTY( RuntimeState )
        EvolutionRecord _evolution{}; ///< 보관 · 소환을 건너 남는 되돌리기 기록
        PROPERTY( RuntimeState )
        PartyOrder _order{ PartyOrder::Attack }; ///< 길들인 직후는 거리와 상관없이 적을 친다
        PROPERTY( RuntimeState )
        TamingResult _lastResult{ TamingResult::None };
        PROPERTY( RuntimeState )
        float32 _pendingHealthRatio{ 0.0f }; ///< `_bPendingHealth` 일 때 어트리뷰트가 열리면 적용할 비율
        PROPERTY( RuntimeState, Min = 0 )
        int64 _pendingExperience{ 0 }; ///< 다음 틱 뒤에 성장 컴포넌트에 더할 누적 경험치
        PROPERTY( RuntimeState, Min = 0 )
        int32 _pendingLevel{ 0 }; ///< 그 경험치를 더하기 전까지의 성장 레벨(기록 값)
        PROPERTY( RuntimeState )
        uint8 _bTamed : 1;
        PROPERTY( RuntimeState )
        uint8 _bSeeded : 1;
        PROPERTY( RuntimeState )
        uint8 _bPendingHealth : 1;
        PROPERTY( RuntimeState )
        uint8 _bDowned : 1; ///< 쓰러진 벌을 이미 매겼다
        PROPERTY( NoSave )
        uint8 _bControlRefused : 1; ///< 조종자 프리팹이 조종자를 세우지 못했다. 프레임마다 다시 시도하지 않는다
        PROPERTY( NoSave )
        uint8 _bSeatsReserved : 1;

        PROPERTY( NoSave )
        int32 _checkedLevel{ 0 }; ///< 진화를 마지막으로 본 레벨 · 충성도. 달라지면 다시 본다
        PROPERTY( NoSave )
        int32 _checkedLoyalty{ 0 };
        PROPERTY( NoSave )
        GameObjectHandle _reservedRider{}; ///< 좌석을 마지막으로 내준 탑승자
        PROPERTY( NoSave )
        GameObjectHandle _controller{}; ///< 세운 길든 조종자 오브젝트(파생 — 세이브에 없다)
        PROPERTY( NoSave )
        TComponentHandle<ControllerComponent> _appliedControl{}; ///< 마지막으로 빙의시킨 조종자. 폰의 조종자가 이것과 다르면 다시 맞춘다
        PROPERTY( NoSave )
        Subscription _damageSubscription{};
    };
} // namespace sw
