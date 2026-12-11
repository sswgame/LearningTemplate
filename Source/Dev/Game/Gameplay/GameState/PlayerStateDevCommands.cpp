/**
 * @file PlayerStateDevCommands.cpp
 * @brief 플레이어 상태(`PlayerStateComponent`)의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 모두 개발 도구라 컴포넌트의 공개 API 에 두지 않는다. 씬 하나를 읽으므로 열린 컴포넌트가 둘이면 `PlayerComponentUtil::findOpen` 이 오류로 멈춘다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Console/DebugHUDRegistrySubsystem.h"
#include "Engine/Console/DebugHUDSectionFormat.h"
#include "Engine/Console/DevCommandRegistrySubsystem.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/Debug/GameplayDebugTarget.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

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
                SceneSubsystem* const    pSceneManager = game::findSubsystem<SceneSubsystem>();
                const GameObjectManager* pManager      = pSceneManager != nullptr ? pSceneManager->findActiveObjectManager() : nullptr;
                if ( pManager == nullptr )
                    return DevCommandFailure::make( "cheat: no active scene" );
                T* const pFound = PlayerComponentUtil::findOpen<T>( pManager );
                if ( pFound == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "cheat: no single open %# in the active scene", T::StaticType()->_name.c_str() );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                return pFound;
            }

            /** @brief `cheat.give <itemID> [count]` — 플레이어 가방에 아이템을 넣습니다(슬롯 · 무게가 모자라면 일부만). */
            static DevCommandResult runGive( const vector<string>& listArgument )
            {
                int32      count                  = 1;
                const bool bInvalidCountArguments = listArgument.empty() || listArgument.size() > 2 || ( listArgument.size() == 2 && DevCommandRegistrySubsystem::readIntArgument( listArgument[1], 1, MathUtil::kMaxInt32, count ) == false );
                if ( bInvalidCountArguments )
                    return DevCommandFailure::invalidArguments();
                const expected<InventoryComponent*, DevCommandFailure> bag = findInActiveScene<InventoryComponent>();
                if ( bag.has_value() == false )
                    return unexpected<DevCommandFailure>( bag.error() );
                const int32                              addedCount = ( *bag )->getInventory().addItem( hashed_string( listArgument[0] ), count );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "cheat.give added %# of %# '%#'", addedCount, count, listArgument[0] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief `cheat.money <amount> [currency]` — 플레이어 지갑에 돈을 더합니다(양수만). 통화를 적지 않으면 기본 통화입니다. */
            static DevCommandResult runMoney( const vector<string>& listArgument )
            {
                int64      amount                  = 0;
                const bool bInvalidAmountArguments = listArgument.empty() || listArgument.size() > 2 || DevCommandRegistrySubsystem::readInt64Argument( listArgument[0], 1, MathUtil::kMaxInt64, amount ) == false;
                if ( bInvalidAmountArguments )
                    return DevCommandFailure::invalidArguments();
                const expected<WalletComponent*, DevCommandFailure> walletComponent = findInActiveScene<WalletComponent>();
                if ( walletComponent.has_value() == false )
                    return unexpected<DevCommandFailure>( walletComponent.error() );
                const hashed_string currency = listArgument.size() == 2 ? hashed_string( listArgument[1] ) : Wallet::getDefaultCurrency();
                Wallet&             wallet   = ( *walletComponent )->getWallet();
                wallet.add( currency, amount );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                if ( listArgument.size() == 2 )
                    replyBuilder.appendFormat( "cheat.money balance %# %#", wallet.getBalance( currency ), listArgument[1] );
                else
                    replyBuilder.appendFormat( "cheat.money balance %# (default currency)", wallet.getBalance( currency ) );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }
        };
    } // namespace

    // 등록 줄은 기능 파일로 옮길 때(165e16647c) 빠졌다 — 함수만 남아 명령이 없었다.
    SW_DEV_COMMAND( CheatGive, "cheat.give", "cheat.give <itemID> [count]", "Add items to the player's inventory (partly when slots or weight run out)", &PlayerStateDevCommandsInternal::runGive );
    SW_DEV_COMMAND( CheatMoney, "cheat.money", "cheat.money <amount> [currency]", "Add money to the player's wallet (default currency when none is given)", &PlayerStateDevCommandsInternal::runMoney );
} // namespace sw
