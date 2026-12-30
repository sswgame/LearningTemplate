/**
 * @file ReputationComponent.h
 * @brief 플레이어 한 명의 세력 평판(`ReputationState`)을 조종자 오브젝트에 두는 컴포넌트입니다. 언리얼 `APlayerState` 에 붙는 기능 컴포넌트 자리입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class ReputationCatalog;

    /**
     * @class ReputationComponent
     * @brief 플레이어 한 명의 평판입니다. 조종자 오브젝트에 다른 플레이어 상태 컴포넌트와 함께 둡니다.
     * @details - 열기: 평판 카탈로그(세력 정의)를 받아 연다(디렉터의 `startGame` — `PlayerComponentUtil::openOn`). 카탈로그는 소유하지 않고 참조만 한다.
     *          - 틱: 날이 넘어가면(월드 상태의 시계 알림) 평판을 한 번 식힌다. 참조해서 쓰는 키트는 식히지 않는다 — 키트 수만큼 거듭 식지 않게.
     *            시계 알림을 쓰는 월드 상태(`PrePhysics`)의 다음 그룹에서 읽는다 — 다른 오브젝트(조종자)의 같은 그룹 틱은 동시에 돌아 데이터 경쟁이다. 디렉터의 규칙은 틱 뒤에 돌아
     *            식힌 평판을 읽는다.
     *          - 찾기 · 세이브: `PlayerComponentUtil` · `DeferredStateRestore`. 정의한 .cpp 가 `StatefulComponentAutoRegister` 로 모든 게임의 스냅샷에 올린다.
     */
    REFLECT( Category = "Framework", DisplayName = "Reputation", Tooltip = "One player's faction reputation, on the controller object (or the director object in a scene without a controller)" )
    class SW_GAME_API ReputationComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ReputationComponent );

        static constexpr TickGroup kTickGroup = TickGroup::PostPhysics;

        /** @brief 평판을 코덱 상태 바이트로만 싣습니다(`io.reflected`). */
        static constexpr bool kStateBytesRoot = true;

        explicit ReputationComponent( GameObject& owner );
        ~ReputationComponent() override;

        /**
         * @brief 평판을 엽니다. 첫 호출만 카탈로그를 쓰고, 들고 있던 복원 바이트가 있으면 그것으로 복원합니다.
         * @return 새 판, 복원, 이미 열림 중 하나입니다.
         */
        [[nodiscard]] GameStateInitResult initialize( const ReputationCatalog& catalog );
        /** @brief @p leader 와 같은 카탈로그로 엽니다. 카탈로그 없이 연 것이면 거절합니다. */
        [[nodiscard]] GameStateInitResult initializeLike( const ReputationComponent& leader );

        /** @brief `_bOpenAtBeginPlay` 면 `_catalogPath` 의 호감 데이터로(비었으면 카탈로그 없이) 엽니다. 데이터를 못 읽으면 열지 않습니다. */
        void onBeginPlay() override;
        /** @brief 열렸으면 이번 틱에 월드 상태의 날이 넘어간 수만큼 평판을 식힙니다. 다시 읽힌 카탈로그가 있으면 틱 뒤에 다시 묶습니다. */
        void onTick( TickContext& context ) override;

        /** @brief 평판을 씁니다. 열리기 전이면 들고 있던 바이트를 그대로 씁니다. 읽기가 거절되면 읽기 전으로 되돌린다. `ComponentStateCodec::captureObject` 가 부릅니다. */
        SW_DECLARE_STATE_IO( StateReadMode::OrRevert );
        /** @brief 열리기 전에 받은 상태는 `_restore` 가 들고 있다가 열 때 적용합니다(`ComponentStateCodec` 계약). */
        SW_DEFERRED_STATE_RESTORE( _restore );

        bool isOpen() const { return _restore.isOpen(); }
        bool isFreshGame() const { return _restore.isFreshGame(); }
        /** @brief 열린 평판입니다. 열리기 전에는 계약 위반으로 멈춥니다(`isOpen` 으로 먼저 거른다). */
        ReputationState& requireReputation()
        {
            if ( _reputation.has_value() == false )
                ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE );
            return *_reputation;
        }
        const ReputationState& requireReputation() const
        {
            if ( _reputation.has_value() == false )
                ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE );
            return *_reputation;
        }

    private:
        /** @brief 평판을 지금 판의 카탈로그에 다시 묶습니다. */
        void relinkCatalog();
        /** @brief 열린 카탈로그(없이 열었으면 빈 카탈로그)로 새 평판을 만듭니다. 상태를 읽을 때 쓴다. */
        [[nodiscard]] optional<ReputationState> makeReputation() const;

    private:
        SharedAssetBinding<ReputationCatalog> _catalog; ///< 연 카탈로그와 평판이 가리키는 판. 카탈로그 없이 열었으면 비었다
        PROPERTY( CustomSave )
        optional<ReputationState> _reputation; ///< 열린 뒤에만 있다(`initialize` · `onBeginPlay`). 상태는 `serializeState` 가 `DeferredStateRestore::serializeSlot` 으로 싣는다
        PROPERTY( CustomSave )
        DeferredStateRestore _restore;
        PROPERTY( Tooltip = "Open without a reputation catalog at begin play - only for scenes without a kit director (the hub); a director opens it with its own catalog" )
        uint8                  _bOpenAtBeginPlay : 1;
        [[maybe_unused]] uint8 _reserved         : 7;
        PROPERTY( Tooltip = "Friendship data to open with at begin play; empty counts values only (no tiers or activities)" )
        AssetRef<ReputationCatalog> _catalogPath{};
    };
} // namespace sw
