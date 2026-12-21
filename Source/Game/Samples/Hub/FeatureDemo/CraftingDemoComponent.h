/**
 * @file CraftingDemoComponent.h
 * @brief 제작(`Crafter`)의 시연입니다 — 같은 씬 캐릭터의 가방에서 재료를 꺼내 작업대 대기열에 넣고, 끝난 결과를 가방에 넣습니다.
 * @details 레시피는 데이터(`*.recipes.xml`)이고 명령은 `craft.enqueue` · `craft.cancel` · `craft.learn` · `craft.level` 이다. 대기열과 배운 레시피는 세이브가 싣는다(가방은 장비 컴포넌트가 싣는다).
 *          시나리오: `game/testbed/automation/crafting.scenario.xml`(무대 maps/inventorydemo).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Asset/AssetRef.h"

#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Character/Control/IGameCommandReceiver.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/RecipeCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CharacterEquipmentComponent;
    struct InventoryCommand;

    /**
     * @class CraftingDemoComponent
     * @brief 작업대 하나의 대기열을 프레임마다 흘립니다. 결과를 넣을 자리가 없으면 그 작업은 기다립니다.
     * @details 넣기 · 빼기는 가방을 바꾸므로 명령(`InventoryCommandKind::Craft` · `CancelCraft`)으로 명령 입구(`ControlSystem::acceptCommand`)를 거친다.
     *          기록 중이면 리플레이에 실리고, 재생은 이 오브젝트의 `IGameCommandReceiver` 포트가 같은 명령을 다시 낸다. 끝난 결과는 캐릭터의 `IItemReceiver` 로 넣는다.
     */
    REFLECT( Category = "FeatureDemo", DisplayName = "Crafting Demo", Tooltip = "Crafting queue of one station over a character's bag" )
    class CraftingDemoComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();
        REFLECT_INTERFACE( IGameCommandReceiver, _commandReceiverPort );

        CraftingDemoComponent();
        ~CraftingDemoComponent() override;

        /** @brief `IGameCommandReceiver` 포트의 몸통입니다 — 재생이 기록된 대기열 명령을 다시 냅니다. 읽지 못하거나 적용이 지면 알리고 건너뛴다. */
        void receiveCommand( BitReader& reader, const AcceptedGameCommand& accepted );
        /** @brief 레시피를 @p count 번 대기열에 넣습니다. 재료는 지금 가방에서 나갑니다. 캐릭터가 없거나 입구가 거절하면(재생 중) 비어 있습니다. */
        optional<CraftResult> enqueue( const hashed_string& recipeID, int32 count );
        /** @brief 대기열 @p index 를 빼고 재료를 돌려받습니다. 돌려줄 자리가 없거나 없는 자리면 false 입니다. */
        [[nodiscard]] bool cancel( int32 index );
        /** @brief 레시피를 배웁니다. 시작한 뒤에만 부른다(시작 전이면 멈춘다 — `requireCrafter`). */
        void learn( const hashed_string& recipeID ) { requireCrafter().learnRecipe( recipeID ); }
        /** @brief 제작 레벨을 정합니다. */
        void setLevel( int32 level ) { _level = level; }

        const hashed_string& getLastResult() const { return _lastResult; }

    protected:
        void               serializeGameState( StateIO& io ) override;
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds frameTime ) override;

    private:
        /** @brief 시작한 판의 제작기입니다. 시작 전이면 호출 순서의 결함이라 모든 구성에서 멈춘다(빈 값으로 답하지 않는다). */
        Crafter& requireCrafter()
        {
            if ( _crafter.has_value() == false )
                ::sw::internal::reportContractViolation( SW_FUNCTION_SIGNATURE );
            return *_crafter;
        }
        /** @brief 같은 씬 캐릭터의 장비 컴포넌트입니다(시작했을 때만). */
        [[nodiscard]] CharacterEquipmentComponent* findCharacter() const;
        /** @brief 입구를 지난 대기열 명령(`Craft` · `CancelCraft`)을 적용합니다(라이브와 재생이 함께 쓴다). 캐릭터가 없거나 빼기가 지면 비어 있습니다. */
        optional<CraftResult> runCommand( const InventoryCommand& command, const AcceptedGameCommand& accepted );
        /** @brief 대기열 명령을 입구에 넘기고, 허락되면 적용합니다. */
        optional<CraftResult> submitCommand( const InventoryCommand& command );

    private:
        PROPERTY( Category = "Data", DisplayName = "Recipes", Tooltip = "Recipe catalog (*.recipes.xml)" )
        AssetRef<RecipeCatalog> _recipePath;
        PROPERTY( Category = "Data", DisplayName = "Station", Tooltip = "Station id recipes ask for" )
        hashed_string _station{};
        PROPERTY( Category = "Data", DisplayName = "Start Level", Min = 1 )
        int32 _startLevel{ 1 };
        PROPERTY( Category = "Scene", DisplayName = "Character", Tooltip = "Object with the CharacterEquipmentComponent whose bag is used" )
        hashed_string _characterName{};

        PROPERTY( RuntimeState, Min = 0 )
        int32 _level{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _finishedCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _queueCount{ 0 };
        PROPERTY( RuntimeState, DefaultName )
        hashed_string _lastResult{ "none" }; ///< 마지막 명령의 `CraftResult` 이름

        BoundAssetRef<RecipeCatalog> _pRecipes; ///< 제작이 빌려 쓴다
        PROPERTY( CustomState )
        optional<Crafter>                              _crafter;             ///< 비어 있으면 시작 전이다(레시피 카탈로그를 받아야 만들 수 있다)
        GameCommandReceiverPort<CraftingDemoComponent> _commandReceiverPort; ///< `REFLECT_INTERFACE` 포트
    };
} // namespace sw
