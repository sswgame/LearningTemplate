#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct WalletDevEntries
     * @brief `WalletComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct WalletDevEntries final : DevEntryExtension<WalletDevEntries, WalletComponent>
    {
        REFLECT_BODY();

        /** @brief 이 지갑이 있는 씬의 하나뿐인 열린 지갑(`PlayerComponentUtil::findOpen`)이 쓰는 통화(`getCurrency`)의 잔액입니다. 없거나 둘 이상이면(오류) 값이 없다. */
        FUNCTION( Watch = "Session.Money", Tooltip = "Balance in the wallet's own currency of the active scene's player wallet (WalletComponent)" )
        optional<int64> findSoleDefaultBalance() const
        {
            // 반사 감시 값은 번호가 가장 작은 지갑을 고른다. 플레이어가 둘이면 그 하나를 조용히 읽지 않게 씬의 열린 지갑을 다시 찾는다.
            const WalletComponent* const pWallet = PlayerComponentUtil::findOpen<WalletComponent>( getTarget().findManager() );
            if ( pWallet == nullptr )
                return nullopt;
            return pWallet->getWallet().getBalance( pWallet->getCurrency() );
        }
    };
} // namespace sw

#include "WalletDevEntries.cpp.gen.inl"
