/**
 * @file PlayerStateDevCommands.cpp
 * @brief 플레이어 상태(`PlayerStateComponent`)의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 모두 개발 도구라 컴포넌트의 공개 API 에 두지 않는다. 대상을 받지 않는 명령은 씬 하나를 읽으므로 열린 컴포넌트가 둘이면 `PlayerComponentUtil::findOpen` 이 오류로 멈춘다(`cheat.playerflag` 는 오브젝트 이름을 받는다).
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationComponentWatch.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Console/Interface/DebugHUDSectionWriter.inl"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/Gameplay/Behavior/FlagRegistry.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Character/Control/Controller/PlayerStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct PlayerStateDevCommandsInternal
        {
            /** @brief 활성 씬의 열린 @p T(씬에 하나)입니다. 없으면 까닭을 담은 실패입니다. */
            template <typename T>
            static expected<T*, DevCommandFailure> findInActiveScene()
            {
                const GameObjectManager* pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::noActiveScene();
                T* const pFound = PlayerComponentUtil::findOpen<T>( pManager );
                if ( pFound == nullptr )
                    return DevCommandFailure::makeFormat( "cheat: no single open %# in the active scene", T::StaticType()->_name.c_str() );
                return pFound;
            }

            /** @brief `cheat.give <itemID> [count]` — 플레이어 가방에 아이템을 넣습니다(슬롯 · 무게가 모자라면 일부만). */
            static DevCommandResult runGive( const vector<string>& listArgument )
            {
                int32      count                  = 1;
                const bool bInvalidCountArguments = listArgument.size() == 2 && DevCommandRegistrySubsystem::readIntArgument( listArgument[1], 1, MathUtil::kMaxInt32, count ) == false;
                if ( bInvalidCountArguments )
                    return DevCommandFailure::invalidArguments();
                const expected<InventoryComponent*, DevCommandFailure> bag = findInActiveScene<InventoryComponent>();
                if ( bag.has_value() == false )
                    return DevCommandFailure::make( bag.error() );
                const int32 addedCount = ( *bag )->requireInventory().addItem( hashed_string( listArgument[0] ), count );
                return DevCommandReply::okFormat( "cheat.give added %# of %# '%#'", addedCount, count, listArgument[0] );
            }

            /** @brief `cheat.money <amount> [currency]` — 플레이어 지갑에 돈을 더합니다(양수만). 통화를 적지 않으면 지갑의 통화(`WalletComponent::getCurrency`)입니다. */
            static DevCommandResult runMoney( const vector<string>& listArgument )
            {
                int64      amount                  = 0;
                const bool bInvalidAmountArguments = DevCommandRegistrySubsystem::readInt64Argument( listArgument[0], 1, MathUtil::kMaxInt64, amount ) == false;
                if ( bInvalidAmountArguments )
                    return DevCommandFailure::invalidArguments();
                const expected<WalletComponent*, DevCommandFailure> walletComponent = findInActiveScene<WalletComponent>();
                if ( walletComponent.has_value() == false )
                    return DevCommandFailure::make( walletComponent.error() );
                const hashed_string currency = listArgument.size() == 2 ? hashed_string( listArgument[1] ) : ( *walletComponent )->getCurrency();
                Wallet&             wallet   = ( *walletComponent )->getWallet();
                wallet.add( currency, amount );
                if ( listArgument.size() == 2 )
                    return DevCommandReply::okFormat( "cheat.money balance %# %#", wallet.getBalance( currency ), listArgument[1] );
                return DevCommandReply::okFormat( "cheat.money balance %# (default currency)", wallet.getBalance( currency ) );
            }

            /**
             * @brief `cheat.playerflag <object> <flag> <value>` — 이름 붙은 오브젝트의 플레이어 상태(`PlayerStateComponent`)에 진행 플래그를 정합니다. 선언되지 않았거나 플레이어의 것이 아닌(`scope="World"`) 플래그면 실패입니다.
             * @details 플레이어 상태는 조종자마다 하나라 씬에 여럿일 수 있다. 그래서 오브젝트를 이름으로 받는다(`findOpen` 으로 하나를 고르지 않는다).
             */
            static DevCommandResult runPlayerFlag( const vector<string>& listArgument )
            {
                int32 value = 0;
                if ( StringUtil::parseInt( listArgument[2], value ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<PlayerStateComponent*> state = AutomationTarget::findComponentInActiveScene<PlayerStateComponent>( listArgument[0] );
                if ( state.has_value() == false )
                    return DevCommandFailure::make( state.error() );
                const optional<FlagName> flag = FlagRegistry::find( listArgument[1] );
                if ( flag.has_value() == false )
                    return DevCommandFailure::makeFormat( "cheat.playerflag: flag '%#' is not declared in a flags table", listArgument[1] );
                GameFlags&                flags = ( *state )->getProgressFlags();
                const optional<FlagScope> scope = FlagRegistry::findScope( *flag );
                if ( scope.has_value() == false || flags.supportsScope( *scope ) == false )
                    return DevCommandFailure::makeFormat( "cheat.playerflag: flag '%#' is not declared with scope=\"Player\" or \"Party\"", listArgument[1] );
                flags.setFlag( *flag, value );
                return DevCommandReply::okFormat( "cheat.playerflag %# = %#", listArgument[1], value );
            }
        };
    } // namespace

    SW_DEV_COMMAND( CheatGive, "cheat.give", "cheat.give <itemID> [count]", "Add items to the player's inventory (partly when slots or weight run out)", &PlayerStateDevCommandsInternal::runGive );
    SW_DEV_COMMAND( CheatMoney, "cheat.money", "cheat.money <amount> [currency]", "Add money to the player's wallet (default currency when none is given)", &PlayerStateDevCommandsInternal::runMoney );
    SW_DEV_COMMAND( CheatPlayerFlag, "cheat.playerflag", "cheat.playerflag <object> <flag> <value>", "Set a progress flag in the named object's player state", &PlayerStateDevCommandsInternal::runPlayerFlag );
} // namespace sw
