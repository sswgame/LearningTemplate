/**
 * @file BombSiteComponent.h
 * @brief 폭파 지점 하나의 라운드입니다. 설치 · 해체는 같은 오브젝트의 상호작용(누르고 있기)을 끝낸 쪽이 `BombRoundState` 에 알립니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Match/BombMission/BombRoundState.h"
#include "Game/Framework/Runtime/Gameplay/Match/RoundSeries.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /**
     * @class BombSiteComponent
     * @brief 지점 하나입니다. 같은 오브젝트에 `InteractableComponent` 가 있어야 합니다.
     * @details 설치 전에는 `_plantInteraction`, 설치 뒤에는 `_defuseInteraction` 정의를 그 상호작용에 넣고, 지금 손댈 수 있는 편의 태그를 필수 태그로 더합니다
     *          (상대 편에게는 안내가 뜨지 않는다). 거리 · 누르는 시간은 정의의 것입니다. 라운드가 끝나면 상호작용을 꺼 진행 중인 누르기를 끊습니다.
     *          셈은 틱 뒤 게임 스레드에서 고정 걸음마다 합니다.
     */
    REFLECT( Category = "Match", DisplayName = "Bomb Site", Tooltip = "Attackers plant here and defenders defuse before the fuse ends" )
    class SW_GAME_API BombSiteComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( BombSiteComponent );

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit BombSiteComponent( GameObject& owner );
        ~BombSiteComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;
        /** @brief 쌓인 걸음만큼 라운드를 흘립니다. 게임 스레드, 틱 밖(프레임 시스템이 부른다). */
        void advancePending( GameObjectManager& manager );
        /** @brief 정한 라운드 수를 먼저 이긴 팀(0 또는 1)입니다. 아직이면 `kNoTeam` 입니다. */
        int32 getMatchWinner() const { return _matchWinner; }

    private:
        void queueStep() { ++_pendingStepCount; }
        /** @brief 한 걸음입니다. 라운드 중이면 지점 규칙을, 대기 중이면 대기를 흘립니다. */
        void advanceStep();
        /** @brief 설치 · 해체를 끝낸 쪽이 지금 손댈 수 있는 편이면 라운드에 알립니다. */
        void onInteractionCompleted( const GameObject& user );
        /** @brief 상호작용의 켜짐과 정의를 지금 라운드 상태에 맞춥니다. */
        void syncInteractable();
        /** @brief 지금 손댈 수 있는 편의 태그입니다. */
        const TagContainer& getActingTags() const;
        /** @brief 지금 라운드의 편이 바뀌었으면 true 입니다. */
        bool isSwapped() const { return BombSides::isSwapped( _series.getRoundIndex(), _swapAfter ); }

    private:
        PROPERTY( Category = "Bomb Site", DisplayName = "Catalog", Tooltip = "Interaction table of the plant and defuse holds (required)" )
        AssetRef<InteractionCatalog> _catalogPath;
        PROPERTY( Category = "Bomb Site", DisplayName = "Plant Interaction", Tooltip = "Interaction kind id attackers hold to plant" )
        CatalogKey<InteractionDef> _plantInteraction{};
        PROPERTY( Category = "Bomb Site", DisplayName = "Defuse Interaction", Tooltip = "Interaction kind id defenders hold to defuse" )
        CatalogKey<InteractionDef> _defuseInteraction{};
        PROPERTY( Category = "Bomb Site", DisplayName = "Round Time", Min = 0.01, Units = s )
        Duration _roundTime{ Duration::fromSeconds( 115 ) };
        PROPERTY( Category = "Bomb Site", DisplayName = "Fuse Time", Min = 0.01, Units = s )
        Duration _fuseTime{ Duration::fromSeconds( 40 ) };
        PROPERTY( Category = "Bomb Site", DisplayName = "Attacker Tags" )
        TagContainer _attackerTags{};
        PROPERTY( Category = "Bomb Site", DisplayName = "Defender Tags" )
        TagContainer _defenderTags{};
        PROPERTY( Category = "Bomb Site", DisplayName = "Rounds To Win", Min = 1 )
        int32 _roundsToWin{ 1 };
        PROPERTY( Category = "Bomb Site", DisplayName = "Swap After", Tooltip = "Sides swap after this many rounds (0 never)", Min = 0 )
        int32 _swapAfter{ 0 };
        PROPERTY( Category = "Bomb Site", DisplayName = "Intermission", Min = 0.0, Units = s )
        Duration _intermission{ Duration::fromSeconds( 5 ) };

        PROPERTY( RuntimeState )
        RoundSeries _series{};
        PROPERTY( RuntimeState, Category = "Bomb Site", DisplayName = "Match Winner", Tooltip = "Runtime, team 0 or 1, -1 none" )
        int32 _matchWinner{ kNoTeam };
        PROPERTY( RuntimeState, Category = "Bomb Site", DisplayName = "Phase", Tooltip = "Runtime, BombRoundPhase" )
        BombRoundPhase _phase{ BombRoundPhase::Waiting };
        PROPERTY( RuntimeState, Category = "Bomb Site", DisplayName = "Winner", Tooltip = "Runtime, team that won the last round (0 or 1), -1 none" )
        int32 _winner{ kNoTeam };
        PROPERTY( RuntimeState )
        float32 _elapsed{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _fuseProgress{ 0.0f };
        PROPERTY( RuntimeState )
        int32 _pendingStepCount{ 0 };
        PROPERTY( Transient )
        int32        _appliedStage{ constant::invalid_index::kInt32 }; ///< 상호작용에 넣어 둔 정의의 (설치/해체, 편 바꿈) 조합
        Subscription _completedSubscription;
    };
} // namespace sw
