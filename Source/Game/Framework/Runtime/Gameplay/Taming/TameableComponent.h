/**
 * @file TameableComponent.h
 * @brief 길들일 수 있는 야생 생물입니다(몬스터 · 동물). 시도 · 먹이 주기 · 길든 뒤의 조종 편 바꾸기를 맡습니다.
 * @details 시도 · 먹이 · 명령은 상태를 정하는 월드(혼자 하는 판 · 서버)가 판정합니다. 접속한 클라이언트는 `TamerComponent` 의 버튼 의도만 보냅니다.
 *          길든 사실(`_bTamed` · 주인 · 호감 · 충성도)만 상태이고, 팀과 조종자는 거기서 다시 세운다(세이브를 읽은 뒤에도 같다). 규칙은 `TamingCatalog` 데이터입니다.
 *          보관 · 소환은 주인의 `TamingRosterComponent` 가 합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Party/PartyComponent.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TamingCatalog.h"

#include "Foundation/Object/ComponentHandle.h"
#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ControllerComponent;
    class GameObject;
    class GameObjectManager;

    /**
     * @class TameableComponent
     * @brief 생물 오브젝트에 하나 붙습니다. 체력은 같은 오브젝트의 `AbilitySystemComponent`, 먹이 · 도구는 길들이는 쪽의 `InventoryComponent` 를 봅니다.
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
        [[nodiscard]] FUNCTION( DevCommand = "taming.tame", Tooltip = "Let the named object try to tame this creature (consumes food)" ) bool tameByName( const hashed_string& tamerName );

        /** @brief 보관에서 다시 세운 생물에 길든 상태를 입힙니다(시작 전에 불러도 된다). 체력 비율은 어트리뷰트가 열린 뒤에 적용합니다. */
        void restoreTamed( const GameObjectHandle& owner, int32 affinity, int32 loyalty, float32 healthRatio, PartyOrder order );
        FUNCTION( Watch = "Taming.Order", Tooltip = "PartyOrder of the tamed creature on target" )
        PartyOrder getOrder() const { return _order; }
        /** @brief 이 생물을 쥐도록 세운 조종자 오브젝트를 지웁니다(보관 직전). */
        void releaseControl( GameObjectManager& manager );

        FUNCTION( Watch = "Taming.Tamed", Tooltip = "1 when the creature on target is tamed" )
        int32 getTamedValue() const { return _bTamed; }
        FUNCTION( Watch = "Taming.Affinity", Tooltip = "Affinity of the creature on target" )
        int32 getAffinity() const { return _affinity; }
        FUNCTION( Watch = "Taming.Loyalty", Tooltip = "Loyalty of the tamed creature on target" )
        int32 getLoyalty() const { return _loyalty; }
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

        void onTick( TickContext& context ) override;

    private:
        /** @brief 길든 상태에서 팀 · 조종자 · 보관 전 체력을 다시 맞춥니다. 게임 스레드, 틱 밖. */
        void syncTamedState( GameObjectManager& manager );
        void syncTeam( const GameObjectManager& manager ) const;
        void syncController( GameObjectManager& manager );
        /** @brief 쓰러진 순간 한 번 충성도를 깎고, 일어나면 다시 셀 준비를 합니다. */
        void applyDownPenalty();
        /** @brief 이 월드가 상태를 정하는 쪽(혼자 하는 판 · 서버)이면 true 입니다. */
        bool    hasAuthority() const;
        float32 computeDistance( const GameObject& tamer ) const;
        /** @brief 결과를 적고, 성공(길들임 · 먹임)이면 true 입니다. */
        bool finish( TamingResult result );

    private:
        PROPERTY( Category = "Taming", DisplayName = "Catalog", Tooltip = "Taming rules (*.taming.xml)" )
        AssetRef<TamingCatalog> _catalogPath{};
        PROPERTY( Category = "Taming", DisplayName = "Species", Tooltip = "Species id in the catalog" )
        hashed_string _speciesID{};
        PROPERTY( Category = "Taming", DisplayName = "Seed", Min = 1, Tooltip = "Seed of the taming roll when the world has no server seed" )
        uint32 _seed{ 1 };

        PROPERTY( RuntimeState )
        GameObjectHandle _tamer{}; ///< 길들인 주인
        PROPERTY( RuntimeState, Min = 0 )
        int32 _affinity{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _loyalty{ 0 };
        PROPERTY( RuntimeState )
        PartyOrder _order{ PartyOrder::Attack }; ///< 길들인 직후는 거리와 상관없이 적을 친다
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        TamingResult _lastResult{ TamingResult::None };
        PROPERTY( RuntimeState )
        float32 _pendingHealthRatio{ 0.0f }; ///< `_bPendingHealth` 일 때 어트리뷰트가 열리면 적용할 비율
        PROPERTY( RuntimeState )
        uint8 _bTamed : 1;
        PROPERTY( RuntimeState )
        uint8 _bSeeded : 1;
        PROPERTY( RuntimeState )
        uint8 _bPendingHealth : 1;
        PROPERTY( RuntimeState )
        uint8 _bDowned : 1; ///< 쓰러진 벌을 이미 매겼다
        PROPERTY( Transient )
        uint8 _bControlRefused : 1; ///< 조종자 프리팹이 조종자를 세우지 못했다. 프레임마다 다시 시도하지 않는다

        PROPERTY( Transient )
        GameObjectHandle _controller{}; ///< 세운 길든 조종자 오브젝트(파생 — 세이브에 없다)
        PROPERTY( Transient )
        TComponentHandle<ControllerComponent> _appliedControl{}; ///< 마지막으로 빙의시킨 조종자. 폰의 조종자가 이것과 다르면 다시 맞춘다
    };
} // namespace sw
