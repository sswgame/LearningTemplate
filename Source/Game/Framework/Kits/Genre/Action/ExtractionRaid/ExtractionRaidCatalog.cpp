#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidCatalog.h"

#include "Core/Log/Logger.h"
#include "Core/Math/Ray.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidStash.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"

namespace sw
{
    namespace
    {
        /** @brief @p itemID 가 @p items 에 있으면 true 입니다. 없으면 그것을 적은 원소 @p pElement · @p ownerID 와 함께 오류를 남깁니다. */
        bool validateItem( const ItemCatalog& items, const utf8* pElement, const hashed_string& ownerID, const hashed_string& itemID )
        {
            if ( items.find( itemID ) != nullptr )
                return true;
            SW_LOG_ERROR_ID( "ExtractionRaidCatalog.UnknownItem", "ExtractionRaidCatalog: <%#> '%#' 가 가리키는 아이템 '%#' 이 아이템 카탈로그에 없습니다", pElement, ownerID.c_str(), itemID.c_str() );
            return false;
        }
    } // namespace

    SW_STATIC_REGISTRATION( ItemFragmentRegistration, ExtractionRaidAmmo, ItemFragmentRegistration::of<ExtractionRaidAmmoFragment>() );
    SW_STATIC_REGISTRATION( ItemFragmentRegistration, ExtractionRaidArmor, ItemFragmentRegistration::of<ExtractionRaidArmorFragment>() );
    SW_STATIC_REGISTRATION( ItemFragmentRegistration, ExtractionRaidWeapon, ItemFragmentRegistration::of<ExtractionRaidWeaponFragment>() );
    SW_STATIC_REGISTRATION( ItemFragmentRegistration, ExtractionRaidHeal, ItemFragmentRegistration::of<ExtractionRaidHealFragment>() );

    string ExtractionRaidRules::makeGearLayout() const
    {
        string layout{ _armorSlot.view() };
        if ( _weaponSlot.empty() == false )
        {
            layout.append( " " );
            layout.append( _weaponSlot.view() );
        }
        return layout;
    }

    bool ExtractionRaidWallDef::isCrossedBy( const float2& from, const float2& to ) const
    {
        // 축마다의 슬랩 판정(`Ray::clipSlab`)에 방향 대신 선분 그대로를 넣어, 거리 구간 [0, 1] 이 선분의 처음과 끝이 된다.
        const float2  span            = to - from;
        const float32 halfX           = _sizeX * 0.5f;
        const float32 halfZ           = _sizeZ * 0.5f;
        float32       nearRatio       = 0.0f;
        float32       farRatio        = 1.0f;
        bool          bEnteredMaxFace = false;
        const bool    bInX            = Ray::clipSlab( from._x, span._x, _x - halfX, _x + halfX, nearRatio, farRatio, bEnteredMaxFace );
        return bInX && Ray::clipSlab( from._y, span._y, _z - halfZ, _z + halfZ, nearRatio, farRatio, bEnteredMaxFace );
    }

    void ExtractionRaidWallDef::appendCorners( float32 margin, vector<float2>& inoutListCorner ) const
    {
        const float32 halfX = _sizeX * 0.5f + margin;
        const float32 halfZ = _sizeZ * 0.5f + margin;
        inoutListCorner.push_back( float2{ _x - halfX, _z - halfZ } );
        inoutListCorner.push_back( float2{ _x + halfX, _z - halfZ } );
        inoutListCorner.push_back( float2{ _x + halfX, _z + halfZ } );
        inoutListCorner.push_back( float2{ _x - halfX, _z + halfZ } );
    }

    ExtractionRaidCatalog::ExtractionRaidCatalog() = default;

    bool ExtractionRaidCatalog::isBlocked( const float2& from, const float2& to ) const
    {
        for ( const ExtractionRaidWallDef& wall : _listWall )
        {
            if ( wall.isCrossedBy( from, to ) )
                return true;
        }
        return false;
    }

    bool ExtractionRaidCatalog::validateOutsideWall( ValidationContext& context, const utf8* pElement, const utf8* pID, float32 x, float32 z ) const
    {
        const float2 point{ x, z };
        if ( isBlocked( point, point ) == false )
            return true;
        context.addError( "ExtractionRaidCatalog.InsideWall", "<%#> '%#' 의 자리 (%#, %#)가 <Wall> 안입니다(닿을 수도 볼 수도 없습니다)", pElement, pID, x, z );
        return false;
    }

    XMLElementReadResult ExtractionRaidCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다.
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, _elementRows );

        bool bValid = true;
        if ( _exitCatalog.isEmpty() )
        {
            context.addError( "ExtractionRaidCatalog.Incomplete", "<Exit> 가 하나 이상 있어야 합니다(나갈 곳이 없는 판은 끝나지 않습니다)" );
            bValid = false;
        }
        bValid = validateOutsideWall( context, "Base", "", _base._x, _base._z ) && bValid;
        for ( const ExtractionRaidExitDef& exit : _exitCatalog.getAll() )
        {
            bValid = validateOutsideWall( context, "Exit", exit._id.c_str(), exit._x, exit._z ) && bValid;
        }
        for ( const ExtractionRaidCrateDef& crate : _crateCatalog.getAll() )
        {
            bValid = validateOutsideWall( context, "Crate", crate._id.c_str(), crate._x, crate._z ) && bValid;
        }
        for ( const ExtractionRaidBotDef& bot : _botCatalog.getAll() )
        {
            bValid = validateOutsideWall( context, "Bot", bot._id.c_str(), bot._x, bot._z ) && bValid;
        }
        return bValid ? result : XMLElementReadResult::makeFailed();
    }

    bool ExtractionRaidCatalog::validateItems( const ItemCatalog& items ) const
    {
        // 방어구 · 총은 장비 칸에 껴야 판정에 든다. 그 칸이 받지 않는 것은 주워도 쓸 수 없어 판을 열 때 알린다(칸 판정은 판이 쓰는 `Equipment` 그대로다).
        const string    layout = _rules.makeGearLayout();
        const Equipment equipment{ items, layout, nullptr, nullptr };
        bool            bValid   = true;
        bool            bHasAmmo = false;
        for ( const ItemDef& item : items.getAll() )
        {
            bHasAmmo = bHasAmmo || item.findFragment<ExtractionRaidAmmoFragment>() != nullptr;
            if ( item.findFragment<ExtractionRaidArmorFragment>() != nullptr && equipment.canEquip( _rules._armorSlot, item._id ) == false )
            {
                SW_LOG_ERROR_ID( "ExtractionRaidCatalog.ArmorNotWearable", "ExtractionRaidCatalog: 방어구 '%#' 를 장비 칸 '%#'(<Rules armorSlot>)에 낄 수 없습니다 - 아이템의 slot 이 그 칸의 종류여야 합니다", item._id.c_str(),
                                 _rules._armorSlot.c_str() );
                bValid = false;
            }
            if ( item.findFragment<ExtractionRaidWeaponFragment>() != nullptr && equipment.canEquip( _rules._weaponSlot, item._id ) == false )
            {
                SW_LOG_ERROR_ID( "ExtractionRaidCatalog.WeaponNotWearable", "ExtractionRaidCatalog: 총 '%#' 를 장비 칸 '%#'(<Rules weaponSlot>)에 낄 수 없습니다 - 칸이 있어야 하고 아이템의 slot 이 그 칸의 종류여야 합니다",
                                 item._id.c_str(), _rules._weaponSlot.c_str() );
                bValid = false;
            }
        }
        if ( bHasAmmo == false )
        {
            SW_LOG_ERROR_ID( "ExtractionRaidCatalog.NoAmmo", "ExtractionRaidCatalog: 아이템 카탈로그에 탄(<%#>)이 하나도 없습니다", ExtractionRaidAmmoFragment::kFragmentName );
            bValid = false;
        }
        for ( const ItemStackParams& supply : _listSupply )
        {
            bValid = validateItem( items, "Supply", supply._item.key(), supply._item.key() ) && bValid;
        }
        for ( const ExtractionRaidCrateDef& crate : _crateCatalog.getAll() )
        {
            bValid = validateItem( items, "Crate", crate._id, crate._item.key() ) && bValid;
        }
        for ( const ExtractionRaidBotDef& bot : _botCatalog.getAll() )
        {
            if ( items.findFragment<ExtractionRaidAmmoFragment>( bot._ammo.key() ) == nullptr )
            {
                SW_LOG_ERROR_ID( "ExtractionRaidCatalog.UnknownBotAmmo", "ExtractionRaidCatalog: <Bot> '%#' 의 탄 '%#' 이 탄(<%#>)인 아이템이 아닙니다", bot._id.c_str(), bot._ammo.c_str(), ExtractionRaidAmmoFragment::kFragmentName );
                bValid = false;
            }
            if ( bot._loot.empty() == false )
                bValid = validateItem( items, "Bot", bot._id, bot._loot.key() ) && bValid;
        }
        return bValid;
    }

    bool ExtractionRaidCatalog::validateCounter( const ExtractionRaidCounter& counter, const ItemCatalog& items ) const
    {
        bool           bValid = true;
        const ShopDef* pShop  = nullptr;
        if ( counter._pShops != nullptr )
        {
            pShop = counter._pShops->find( _rules._shop );
            if ( pShop == nullptr )
            {
                SW_LOG_ERROR_ID( "ExtractionRaidCatalog.UnknownShop", "ExtractionRaidCatalog: <Rules shop> '%#' 인 가게가 가게 카탈로그에 없습니다", _rules._shop.c_str() );
                return false;
            }
            for ( const ShopStockDef& stock : pShop->_listStock )
            {
                bValid = validateItem( items, "Stock", pShop->_id, stock._itemID.key() ) && bValid;
                // 가게의 재고는 판과 함께 사라져 다시 들어오면 채워지고, 잠금 조건은 볼 깃발이 없어 늘 잠긴다.
                if ( stock.hasFiniteStock() || stock._requirement.empty() == false )
                {
                    SW_LOG_ERROR_ID( "ExtractionRaidCatalog.StockNotSupported", "ExtractionRaidCatalog: 창구의 <Stock> '%#' 은 count(재고) · requires(잠금)를 못 씁니다", stock._itemID.c_str() );
                    bValid = false;
                }
            }
        }
        if ( counter._pRecipes != nullptr )
        {
            // 창구에는 제작대도 레벨도 없다. 빈 가방으로 물어 재료가 있어도 만들 수 없는 제작법을 가른다(판정은 만들 때의 `Crafter` 그대로다).
            const Crafter   crafter{ *counter._pRecipes };
            const Inventory emptyBag{ items, 0 };
            for ( const RecipeDef& recipe : counter._pRecipes->getAll() )
            {
                const CraftResult result      = crafter.evaluate( recipe._id, emptyBag, hashed_string{}, 0, 1 );
                const bool        bNeedsBench = result == CraftResult::WrongStation || result == CraftResult::LevelTooLow;
                const bool        bNeedsWait  = result == CraftResult::NotLearned || recipe._time > 0.0f; // 창구의 제작은 대기열이 없다
                if ( bNeedsBench || bNeedsWait )
                {
                    SW_LOG_ERROR_ID( "ExtractionRaidCatalog.RecipeNotCraftable", "ExtractionRaidCatalog: 제작법 '%#' 은 창구에서 만들 수 없습니다(제작대 · 레벨 · 시간 · 배워야 하는 제작법)", recipe._id.c_str() );
                    bValid = false;
                }
            }
        }
        if ( counter._pQuests == nullptr )
            return bValid;
        if ( pShop == nullptr )
        {
            SW_LOG_ERROR_ID( "ExtractionRaidCatalog.QuestWithoutShop", "ExtractionRaidCatalog: 의뢰 보상의 통화를 정할 가게가 없습니다 - 의뢰에는 가게가 있어야 합니다" );
            return false;
        }
        for ( const QuestDef& quest : counter._pQuests->getAll() )
        {
            bool bSupported = quest._requiredLevel == 0; // 판에는 레벨이 없다
            for ( const QuestStep& stage : quest._listStage )
            {
                // 시간은 세지 않고 선택지를 고를 곳이 없다
                bSupported = bSupported && stage._timeLimit <= Duration::zero() && stage._listBranch.empty();
                for ( const QuestObjective& objective : stage._listObjective )
                {
                    const bool bKill    = objective._type == hashed_string( ExtractionRaidCounter::kKillObjective ) && _botCatalog.find( objective._target ) != nullptr;
                    const bool bDeliver = objective._type == hashed_string( ExtractionRaidCounter::kDeliverObjective ) && objective._item.empty() == false;
                    bSupported          = bSupported && ( bKill || bDeliver );
                }
                // 보상은 가게 통화의 돈뿐이다. 아이템은 보관함이 차 있으면 조용히 사라진다
                bSupported = bSupported && stage._reward._items.isEmpty() && stage._reward._listAction.empty();
                for ( const StatValue& value : stage._reward._values.getValues() )
                {
                    bSupported = bSupported && value._name == pShop->_currency;
                }
            }
            if ( bSupported == false )
            {
                SW_LOG_ERROR_ID( "ExtractionRaidCatalog.UnsupportedQuest", "ExtractionRaidCatalog: 의뢰 '%#' 은 이 판이 못 합니다 - 목표는 Kill(<Bot id>) · Deliver(item), 보상은 '%#' 돈, 레벨 · 시간 · 선택지는 없습니다",
                                 quest._id.c_str(), pShop->_currency.c_str() );
                bValid = false;
            }
        }
        return bValid;
    }

    /** @brief `ExtractionRaidCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( ExtractionRaidCatalog, ExtractionRaidCatalog, SW_KIT_API, ExtractionRaidCatalog::kAssetType.withLoader( AssetTypeLoader::of<ExtractionRaidCatalog>( MemoryTag::Game ) ) );
} // namespace sw
