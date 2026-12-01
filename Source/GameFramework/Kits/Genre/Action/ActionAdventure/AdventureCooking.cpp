#include "pch.h"

#include "GameFramework/Kits/Genre/Action/ActionAdventure/AdventureCooking.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "GameFramework/Runtime/Foundation/GameData/GameDataXML.h"
#include "GameFramework/Runtime/Foundation/GameData/XMLCatalogReadResult.h"
#include "GameFramework/Runtime/Gameplay/Inventory/Inventory.h"
#include "GameFramework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "GameFramework/Runtime/Gameplay/Inventory/ItemStackList.h"
#include "GameFramework/Runtime/Gameplay/Inventory/RecipeCatalog.h"

namespace sw
{
    namespace
    {
        /** @brief 레시피의 재료가 냄비와 똑같은지(종류와 개수 모두) 확인합니다. */
        bool isSameItems( const ItemStackList& lhs, const ItemStackList& rhs )
        {
            if ( lhs.getItems().size() != rhs.getItems().size() )
                return false;
            for ( const auto& [itemID, count] : lhs.getItems() )
            {
                if ( rhs.getItemCount( itemID ) != count )
                    return false;
            }
            return true;
        }
    } // namespace
} // namespace sw

namespace sw
{
    AdventureCooking::AdventureCooking()
        : _effectCatalog{}
        , _rules{}
    {
    }

    uint32 AdventureCooking::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        AdventureCookingRulesDef rules;
        if ( root.readProperties( rules, context ) == false )
            return 0;
        _rules                                 = rules;
        using Element                          = XMLCatalogElement<AdventureCooking>;
        static constexpr Element kArrElement[] = {
            Element::of<&AdventureCooking::_effectCatalog>( "Effect" ),
        };
        return XMLCatalogReadResult::readInTableOrder( *this, root, context, kArrElement )._loadedCount;
    }

    AdventureCookResult AdventureCooking::evaluate( const ItemCatalog& items, const vector<hashed_string>& listIngredient, AdventureDish& outDish ) const
    {
        outDish = AdventureDish{};
        if ( listIngredient.empty() )
            return AdventureCookResult::EmptyPot;
        if ( static_cast<int32>( listIngredient.size() ) > _rules._maxIngredientCount )
            return AdventureCookResult::TooManyIngredients;
        int32         heartQuarters = 0;
        float32       potency       = 0.0f;
        float32       duration      = 0.0f;
        hashed_string effect{};
        bool          bMixed = false;
        for ( const hashed_string& ingredientID : listIngredient )
        {
            const AdventureIngredientFragment* pIngredient = items.findFragment<AdventureIngredientFragment>( ingredientID );
            if ( pIngredient == nullptr )
                return AdventureCookResult::UnknownIngredient;
            heartQuarters += pIngredient->_heartQuarters;
            if ( pIngredient->_effect.empty() )
                continue;
            // 효과는 다른 파일(요리 카탈로그)이라 아이템을 읽을 때 볼 수 없다. 모르는 효과를 1 단계로 굴리지 않고 여기서 멈춘다.
            if ( _effectCatalog.find( pIngredient->_effect ) == nullptr )
            {
                SW_LOG_ERROR_ID( "AdventureCooking.IngredientUndeclaredEffect", "AdventureCooking: ingredient '%#' has an undeclared effect '%#'", ingredientID.c_str(), pIngredient->_effect.c_str() );
                return AdventureCookResult::UndeclaredEffect;
            }
            if ( effect.empty() )
                effect = pIngredient->_effect;
            else if ( ( effect == pIngredient->_effect ) == false )
                bMixed = true;
            potency += pIngredient->_potency;
            duration += static_cast<float32>( pIngredient->_durationSeconds.toSeconds() );
        }
        if ( bMixed )
        {
            // 서로 다른 효과는 서로를 지운다. 효과도 회복 배율도 없는 수상한 요리가 된다.
            outDish._itemID        = _rules._dubiousDish;
            outDish._heartQuarters = _rules._dubiousHeartQuarters;
            outDish._bDubious      = SW_TRUE;
            return AdventureCookResult::Ok;
        }
        outDish._itemID        = _rules._genericDish;
        outDish._heartQuarters = static_cast<int32>( static_cast<float32>( heartQuarters ) * _rules._heartScale + 0.5f );
        if ( effect.empty() )
            return AdventureCookResult::Ok;
        const AdventureCookEffectDef* pEffect = _effectCatalog.find( effect );
        outDish._effect                       = effect;
        outDish._potency                      = potency;
        outDish._duration                     = duration + static_cast<float32>( _rules._durationPerIngredientSeconds.toSeconds() ) * static_cast<float32>( listIngredient.size() );
        outDish._effectTier                   = 1;
        if ( pEffect != nullptr )
        {
            if ( potency >= pEffect->_tier3Potency )
                outDish._effectTier = 3;
            else if ( potency >= pEffect->_tier2Potency )
                outDish._effectTier = 2;
            outDish._duration = MathUtil::min( outDish._duration, static_cast<float32>( pEffect->_maxDurationSeconds.toSeconds() ) );
        }
        return AdventureCookResult::Ok;
    }

    AdventureCookResult AdventureCooking::cook( const vector<hashed_string>& listIngredient, Inventory& inventory, Crafter& crafter, const RecipeCatalog& recipes,
                                                int32 level, AdventureDish& outDish ) const
    {
        const ItemCatalog* pItems = inventory.getCatalog();
        if ( pItems == nullptr )
            return AdventureCookResult::UnknownIngredient;
        const AdventureCookResult result = evaluate( *pItems, listIngredient, outDish );
        if ( result != AdventureCookResult::Ok )
            return result;
        ItemStackList pot;
        for ( const hashed_string& ingredientID : listIngredient )
        {
            pot.addItem( ingredientID, 1 );
        }
        if ( inventory.hasItems( pot ) == false )
            return AdventureCookResult::MissingIngredients;

        // 이름이 있는 요리를 만든다. 재료가 똑같은 냄비 레시피가 있으면 기반 제작으로 만든다(수상한 요리는 이름이 없다).
        if ( outDish._bDubious == SW_FALSE )
        {
            for ( const RecipeDef& recipe : recipes.getAll() )
            {
                const bool bSingleOutput   = recipe._outputs.getItems().size() == 1;
                const bool bRecipeMismatch = ( recipe._station == _rules._station ) == false || bSingleOutput == false || isSameItems( recipe._inputs, pot ) == false;
                if ( bRecipeMismatch )
                    continue;
                const CraftResult craftResult = crafter.craft( recipe._id, inventory, _rules._station, level );
                if ( craftResult == CraftResult::NoRoom )
                    return AdventureCookResult::NoRoom;
                if ( craftResult != CraftResult::Ok )
                    break; // 아직 모르는 레시피이거나 레벨이 부족하면 일반 요리로 넘어간다
                outDish._itemID       = recipe._outputs.getItems().front()._itemID;
                outDish._bNamedRecipe = SW_TRUE;
                return AdventureCookResult::Ok;
            }
        }

        // 요리가 들어가지 않으면 소비 전 인벤토리로 되돌린다 — 재료를 id 로 다시 넣으면 개체 상태(내구도 · 꾸미기)가 새것이 된다
        const Inventory before = inventory;
        for ( const auto& [itemID, count] : pot.getItems() )
        {
            (void)inventory.consumeItem( itemID, count ); // 재료는 위의 hasItems 가 확인했다
        }
        if ( inventory.addItem( outDish._itemID, 1 ) == 1 )
            return AdventureCookResult::Ok;
        inventory = before;
        return AdventureCookResult::NoRoom;
    }
} // namespace sw

namespace sw
{
    SW_ITEM_FRAGMENT( AdventureIngredient, AdventureIngredientFragment );

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<AdventureCooking>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( AdventureCooking, AdventureCooking, SW_KIT_API, AdventureCooking::kAssetType.withLoader( AssetTypeLoader::of<AdventureCooking>( MemoryTag::Game ) ) );
} // namespace sw
