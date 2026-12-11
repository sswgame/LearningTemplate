/**
 * @file FarmGameModeComponentWatches.cpp
 * @brief `FarmGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Input/Map/GameInputView.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmAutoFarmerAIComponent.h"
#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ShopCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/WalletComponent.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"
#include "Game/Framework/Runtime/World/Query/WalkSweep.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        [[nodiscard]] bool tryGetFarmerX( const FarmGameModeComponent& gameMode, float64& outValue )
        {
            outValue = static_cast<float64>( gameMode.getPlayerPosition()._value._x );
            return true;
        }

        [[nodiscard]] bool tryGetTilledCount( const FarmGameModeComponent& gameMode, float64& outValue )
        {
            const FarmField& field       = gameMode.getField();
            int32            tilledCount = 0;
            for ( int32 y = 0; y < field.getHeight(); ++y )
            {
                for ( int32 x = 0; x < field.getWidth(); ++x )
                {
                    const FarmTile* pTile = field.findTile( x, y );
                    tilledCount += pTile != nullptr && pTile->_bTilled != SW_FALSE ? 1 : 0;
                }
            }
            outValue = tilledCount;
            return true;
        }

        [[nodiscard]] bool tryGetCropCount( const FarmGameModeComponent& gameMode, float64& outValue )
        {
            outValue = gameMode.getField().getCropCount();
            return true;
        }

        /** @brief 감시 값 `Farm.FarmerControllerKind` 입니다. 자동 농부 AI 가 쥐었으면 `AI`, 아니면 `Player` 입니다. */
        [[nodiscard]] bool tryGetFarmerControllerKind( const FarmGameModeComponent& gameMode, AutomationWatchValue& outValue )
        {
            outValue.setEnum( gameMode.isFarmerDrivenByAI() ? PawnControllerKind::AI : PawnControllerKind::Player );
            return true;
        }
    } // namespace

    SW_AUTOMATION_COMPONENT_WATCH( farmFarmerX, "Farm.FarmerX", "World X of the farmer", FarmGameModeComponent, &tryGetFarmerX, Simulation );
    SW_AUTOMATION_GETTER_WATCH( farmFarmerTool, "Farm.FarmerTool", "FarmTool name of the tool in the farmer's hand", FarmGameModeComponent, &FarmGameModeComponent::getTool, Simulation );
    SW_AUTOMATION_GETTER_WATCH( farmFarmerWalking, "Farm.FarmerWalking", "1 while the farmer walked last tick (0 once the move input ends)", FarmGameModeComponent, &FarmGameModeComponent::isFarmerWalking, Simulation );
    SW_AUTOMATION_COMPONENT_WATCH( farmTilledCount, "Farm.TilledCount", "Tilled field tiles", FarmGameModeComponent, &tryGetTilledCount, Simulation );
    SW_AUTOMATION_COMPONENT_WATCH( farmCropCount, "Farm.CropCount", "Field tiles with a crop", FarmGameModeComponent, &tryGetCropCount, Simulation );
    SW_AUTOMATION_GETTER_WATCH( farmRaining, "Farm.Raining", "1 while the shared session weather is rain (its wetness is half or more)", FarmGameModeComponent, &FarmGameModeComponent::isRaining, Simulation );
    SW_AUTOMATION_COMPONENT_WATCH( farmFarmerControllerKind, "Farm.FarmerControllerKind", "PawnControllerKind name of who holds the farmer (AI is the auto farmer AI)", FarmGameModeComponent,
                                   &tryGetFarmerControllerKind, Simulation );
} // namespace sw
