/**
 * @file WalletComponent.h
 * @brief 플레이어 한 명의 지갑(통화별 잔액)을 조종자 오브젝트에 두는 컴포넌트입니다. 언리얼 `APlayerState` 에 붙는 기능 컴포넌트 자리입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class WalletComponent
     * @brief 플레이어 한 명의 지갑입니다. 조종자 오브젝트에 다른 플레이어 상태 컴포넌트(`InventoryComponent` · `QuestLogComponent` · `ReputationComponent`)와 함께 둡니다.
     * @details - 열기: 카탈로그가 없어 만들 때부터 열려 있다. 새 판인지(`isFreshGame`)는 복원 바이트를 받았는지로 정한다 — 디렉터가 시작 돈을 넣을지 볼 때 묻는다.
     *          - 찾기 · 세이브: `PlayerComponentUtil` · `DeferredStateRestore`. 정의한 .cpp 가 `StatefulComponentAutoRegister` 로 모든 게임의 스냅샷에 올린다.
     */
    REFLECT( Category = "Framework", DisplayName = "Wallet", Tooltip = "One player's wallet, on the controller object (or the director object in a scene without a controller)" )
    class SW_GAME_API WalletComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( WalletComponent );

        /** @brief 지갑을 코덱 상태 바이트로만 싣습니다(`io.reflected`). */
        static constexpr bool kStateBytesRoot = true;

        explicit WalletComponent( GameObject& owner );
        ~WalletComponent() override;

        /** @brief 지갑을 씁니다. 읽기는 멤버에 바로 읽으므로 거절되면 읽기 전으로 되돌린다. `ComponentStateCodec::captureObject` 가 부릅니다. */
        SW_DECLARE_STATE_IO( StateReadMode::OrRevert );
        /** @brief 열리기 전에 받은 상태는 `_restore` 가 들고 있다가 열 때 적용합니다(`ComponentStateCodec` 계약). */
        SW_DEFERRED_STATE_RESTORE( _restore );

        /** @brief 늘 true 입니다 — `PlayerComponentUtil::findOpen` 의 약속을 다른 플레이어 상태 컴포넌트와 같게 둔다. */
        bool          isOpen() const { return _restore.isOpen(); }
        bool          isFreshGame() const { return _restore.isFreshGame(); }
        Wallet&       getWallet() { return _wallet; }
        const Wallet& getWallet() const { return _wallet; }
        /** @brief 이 플레이어가 값을 치르고 보상을 받는 게임 안 통화입니다. 통화를 따로 적지 않는 비용(강화 · 스킬 초기화 · 수련)과 보상이 모두 이것을 쓴다. */
        const hashed_string& getCurrency() const { return _currency; }
        /** @brief 이 지갑이 있는 씬의 하나뿐인 열린 지갑(`PlayerComponentUtil::findOpen`)이 쓰는 통화(`getCurrency`)의 잔액입니다. 없거나 둘 이상이면(오류) 값이 없다. */
        FUNCTION( Watch = "Session.Money", Tooltip = "Balance in the wallet's own currency of the active scene's player wallet (WalletComponent)" )
        optional<int64> findSoleDefaultBalance() const;
        /** @brief @p object 가 값을 치를 지갑입니다. 폰을 쥔 조종자 오브젝트의 것이고, 조종자가 없거나(NPC · 무대) 조종자에 지갑이 없으면 자기 것입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] static WalletComponent* findForObject( const GameObjectManager* pManager, GameObject& object );

    private:
        PROPERTY( Required, Category = "Wallet", DisplayName = "Currency", Tooltip = "Currency the player pays costs and receives rewards in when the cost or reward names none" )
        hashed_string _currency{};
        PROPERTY( RuntimeState )
        Wallet _wallet{};
        PROPERTY( CustomSave )
        DeferredStateRestore _restore;
    };
} // namespace sw
