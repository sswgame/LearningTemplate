#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/FormatString.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief 장착 조건(`<Requires …/>`)의 칸입니다. `set` · `equippedTag` · `characterTag` · `bodyShape` 중 정확히 하나를 적는다(읽기가 본다). 몸 모양은 이름 목록이라 손으로 푼다. */
    REFLECT()
    struct EquipmentRequiresParams
    {
        REFLECT_BODY();

        PROPERTY()
        optional<hashed_string> _set{};
        PROPERTY( Min = 0 )
        int32 _pieces{ 0 }; ///< 적지 않으면 세트를 다 갖춘 조건이다
        PROPERTY()
        optional<string> _equippedTag{};
        PROPERTY()
        optional<string> _characterTag{};
        PROPERTY( Name = "bodyShape" )
        vector<hashed_string> _listBodyShape{};
    };

    namespace
    {
        struct ItemCatalogInternal
        {
            /** @brief `<Requires>` 하나를 읽습니다. 조건 속성이 없거나 둘 이상이면 경고를 남기고 false 를 반환합니다. */
            [[nodiscard]] static bool readRequires( const XMLNode& node, EquipmentCondition& outCondition, ValidationContext& context, const utf8* pItemID )
            {
                auto [params, bParamsRead] = XMLFields::readProperties<EquipmentRequiresParams>( node, context );
                if ( bParamsRead == false ) // 모르는 속성 · 깨진 pieces 는 오류다
                    return false;
                const int32 typeCount = ( params._set.has_value() ? 1 : 0 ) + ( params._equippedTag.has_value() ? 1 : 0 ) + ( params._characterTag.has_value() ? 1 : 0 ) + ( params._listBodyShape.empty() ? 0 : 1 );
                if ( typeCount != 1 )
                {
                    context.addWarning( "ItemCatalog.ItemRequiresNeedsExactly", "item '%#' <Requires> needs exactly one of set / equippedTag / characterTag / bodyShape", pItemID );
                    return false;
                }
                // 속성은 공통 조건 · 동작의 줄임말이다. 칸은 읽기 때의 정적 검사(조건 순환 · 없는 세트)가 읽는다.
                StringBuilder<constant::buffer::kMax256> text;
                if ( params._set.has_value() )
                {
                    outCondition._uniqueID = *params._set;
                    outCondition._type     = params._pieces > 0 ? EquipmentConditionType::SetPieces : EquipmentConditionType::SetComplete;
                    if ( outCondition._uniqueID.empty() )
                        return false;
                    if ( params._pieces > 0 )
                        text.appendFormat( "setPieces(%#, %#)", outCondition._uniqueID.c_str(), params._pieces );
                    else
                        text.appendFormat( "setComplete(%#)", outCondition._uniqueID.c_str() );
                }
                else if ( params._equippedTag.has_value() || params._characterTag.has_value() )
                {
                    const bool        bEquipped = params._equippedTag.has_value();
                    const string_view tagText   = bEquipped ? string_view( *params._equippedTag ) : string_view( *params._characterTag );
                    outCondition._type          = bEquipped ? EquipmentConditionType::EquippedTag : EquipmentConditionType::CharacterTag;
                    const optional<TagID> tag   = TagRegistry::find( tagText );
                    if ( tag.has_value() == false )
                    {
                        context.addError( "ItemCatalog.TagUndeclared", "item '%#' <Requires> tag '%#' is not declared in the tag tables (*.tags.xml)", pItemID, tagText );
                        return false;
                    }
                    outCondition._tag = *tag;
                    text.appendFormat( "%#(%#)", bEquipped ? "equippedTag" : "tag", tagText );
                }
                else
                {
                    outCondition._type = EquipmentConditionType::BodyShape;
                    text.append( "bodyShape(" );
                    StringUtil::appendJoined( text, params._listBodyShape, ", ", []( const hashed_string& name )
                    { return name.c_str(); } );
                    text.append( ')' );
                }
                return ConditionExpr::compile( text.view(), context.getSourceLabel(), outCondition._expr, GameFlags::makeNameResolver() );
            }

            /**
             * @brief 키트가 선언한 모든 조각 이름입니다. 키트 DLL 이 없는 바이너리(에디터 · 서버 · 쿠커 · 다른 게임 모드)도 이 표로 오타와 안 올라온 키트의 조각을 가른다.
             * @details 등록된 조각이 이 표에 없으면 읽기 오류라, 키트가 이름을 빠뜨리면 그 키트의 테스트가 진다.
             */
            static constexpr const utf8* kArrDeclaredFragment[] = {
                "GridShape",            // GameFramework(ItemGridShape)
                "ArmorLayer",           // GameFramework(ArmorLayerFragment)
                "HandCraft",            // GameFramework(HandCraftFragment)
                "Readable",             // GameFramework(ReadableFragment)
                "AdventureIngredient",  // Game_ActionAdventure
                "BattleRoyaleArmor",    // Game_BattleRoyale
                "BattleRoyaleBackpack", // Game_BattleRoyale
                "SurvivalHorrorItem",   // Game_SurvivalHorror
                "MonsterHuntAlchemy",   // Game_MonsterHuntRPG
                "RestaurantIngredient", // Game_Restaurant
                "WesternFood",          // Game_OpenWorldWestern
                "WesternClothing",      // Game_OpenWorldWestern
                "WesternHuntWeapon",    // Game_OpenWorldWestern
                "KartItem",             // Game_KartRacing
                "PartyItem",            // Game_PartyArena
                "MetroidvaniaCharm",    // Game_Metroidvania
                "ExtractionRaidAmmo",   // Game_ExtractionRaid
                "ExtractionRaidArmor",  // Game_ExtractionRaid
                "ExtractionRaidWeapon", // Game_ExtractionRaid
                "ExtractionRaidHeal",   // Game_ExtractionRaid
            };

            /** @brief 강화 한 단계(`<Level>`)를 읽습니다. 모르는 자식 원소는 오류입니다. */
            [[nodiscard]] static bool readEnhanceLevel( const XMLNode& node, EnhanceLevelDef& outLevel, ValidationContext& context )
            {
                auto [level, bValid]                     = XMLFields::readProperties<EnhanceLevelDef>( node, context );
                static constexpr const utf8* kArrChild[] = { "Stats", "Material", "Salvage" };
                for ( const XMLNode child : node.children() )
                {
                    if ( child.isElement() && XMLNode::isKnownName( child.getName(), kArrChild ) == false )
                    {
                        context.addError( "ItemCatalog.UnknownEnhanceElement", "<Level> has an unknown element <%#>", child.getName() );
                        bValid = false;
                    }
                }
                const XMLNode statNode = node.findChild( "Stats" );
                if ( statNode )
                    bValid = level._stats.readAttributes( statNode, context ) && bValid;
                bValid   = level._materials.readLines( node, "Material", context ) && bValid;
                bValid   = level._salvage.readLines( node, "Salvage", context ) && bValid;
                outLevel = std::move( level );
                return bValid;
            }

            /** @brief 칸 · 강화 · 착용 효과 칸이 장비가 아닌 아이템에 적혔는지 봅니다. */
            [[nodiscard]] static bool validateEquipmentParams( const ItemDef& def, ValidationContext& context )
            {
                const utf8* const pID                 = def._id.c_str();
                bool              bValid              = true;
                const bool        bHasSocketOrEnhance = def._listSocket.empty() == false || def._enhanceTableID.empty() == false;
                const bool        bCannotCarryState   = def.isEquipment() == false || def._maxStack > 1;
                if ( bHasSocketOrEnhance && bCannotCarryState )
                {
                    context.addError( "ItemCatalog.SocketNeedsEquipment", "item '%#' has sockets or enhance - only equipment with maxStack 1 can carry them", pID );
                    bValid = false;
                }
                if ( def._listSocket.size() > InventorySlot::kMaxSockets )
                {
                    context.addError( "ItemCatalog.TooManySockets", "item '%#' has %# sockets - the limit is %#", pID, static_cast<uint32>( def._listSocket.size() ), InventorySlot::kMaxSockets );
                    bValid = false;
                }
                if ( def._socketType.empty() == false && def._maxDurability > 0.0f )
                {
                    // 끼운 것은 겹침 키(id · 품질)만 남아 내구도를 잃는다(`InventorySlot::SocketedItem`)
                    context.addError( "ItemCatalog.SocketableDurability", "item '%#' has socketType and durability - a socketed item keeps no durability", pID );
                    bValid = false;
                }
                const bool bNeverWorn = def.isEquipment() == false && def._socketType.empty();
                if ( def._listWornEffect.empty() == false && bNeverWorn )
                {
                    context.addError( "ItemCatalog.WornEffectsNeedEquipment", "item '%#' has wornEffects but is neither equipment nor socketable", pID );
                    bValid = false;
                }
                return bValid;
            }

            /** @brief `<Evolve>` 분기의 검사입니다. 장비만 진화하고, 아이템에는 호감 · 시간대 · 장소 · 교환을 주는 곳이 없다. */
            [[nodiscard]] static bool validateEvolution( const ItemDef& def, const EvolutionDef& evolution, ValidationContext& context )
            {
                if ( def.isEquipment() == false || def._maxStack > 1 )
                {
                    context.addError( "ItemCatalog.EvolutionNeedsEquipment", "item '%#' has <Evolve> - only equipment with maxStack 1 evolves", def._id.c_str() );
                    return false;
                }
                constexpr EvolutionCondition kSupported   = EvolutionCondition::Item | EvolutionCondition::Level | EvolutionCondition::Material;
                const utf8* const            pUnsupported = evolution.findUnsupportedCondition( kSupported );
                if ( pUnsupported == nullptr )
                    return true;
                context.addError( "ItemCatalog.EvolutionConditionUnsupported", "item '%#' cannot evolve by '%#' - items have no such condition", def._id.c_str(), pUnsupported );
                return false;
            }

            /** @brief 부옵션 줄(`<Option>`)과 줄 수(`options`)가 맞는지 봅니다. 줄마다 id 가 있고 겹치지 않아야 하며 `min <= max` 입니다. */
            [[nodiscard]] static bool validateOptionLines( const ItemDef& def, ValidationContext& context )
            {
                if ( def._optionCount == 0 && def._listChoice.empty() )
                    return true;
                const utf8* const pID           = def._id.c_str();
                bool              bValid        = true;
                const bool        bSingleGear   = def.isEquipment() && def._maxStack == 1;
                const bool        bCountInRange = 0 < def._optionCount && def._optionCount <= static_cast<int32>( def._listChoice.size() );
                if ( bSingleGear == false || bCountInRange == false )
                {
                    context.addError( "ItemCatalog.OptionCount", "item '%#' needs to be equipment with maxStack 1 and 1..%# options (options=%#)", pID, static_cast<uint32>( def._listChoice.size() ), def._optionCount );
                    bValid = false;
                }
                for ( const ItemOptionDef& option : def._listChoice )
                {
                    const bool bRepeated = VectorUtil::findBy<&ItemOptionDef::_id>( def._listChoice, option._id ) != &option;
                    const bool bBadRange = option._id.empty() || option._min > option._max;
                    if ( bBadRange || bRepeated )
                    {
                        context.addError( "ItemCatalog.OptionLine", "item '%#' has an <Option> with no id, min above max, or a repeated id", pID );
                        bValid = false;
                    }
                }
                return bValid;
            }

            /**
             * @brief `Stats` · `Requires` · `Salvage` · `Evolve` · `Option` 밖의 자식 원소를 조각으로 읽어 @p outDef 에 붙입니다. 선언했지만 등록되지 않은 조각은 원문으로 맡습니다.
             * @details 선언 표에 없는 원소, 같은 조각 둘, 틀린 조각, 선언 표에 없는 등록 조각은 오류를 남기고 false 입니다(끝까지 읽는다).
             */
            [[nodiscard]] static bool readFragmentList( const XMLNode& node, ItemDef& outDef, ValidationContext& context )
            {
                static constexpr const utf8* kArrBuiltInChild[] = { "Stats", "Requires", "Salvage", "Evolve", "Option" };
                bool                         bValid             = true;
                for ( const XMLNode child : node.children() )
                {
                    if ( child.isElement() == false || XMLNode::isKnownName( child.getName(), kArrBuiltInChild ) )
                        continue;
                    const ItemFragmentRegistration* pType     = ItemFragmentRegistry::find( child.getName() );
                    const bool                      bNameOnly = pType != nullptr && pType->_pfnRead == nullptr; // 이름만 올린 조각은 선언이고 읽지 못한 조각이다
                    if ( bNameOnly )
                        pType = nullptr;
                    const bool bDeclared = bNameOnly || XMLNode::isKnownName( child.getName(), kArrDeclaredFragment );
                    if ( bDeclared == false )
                    {
                        if ( pType != nullptr )
                        {
                            context.addError( "ItemCatalog.UndeclaredFragment", "item '%#' uses fragment <%#> that is registered but missing from the declared fragment table (ItemCatalog.cpp kArrDeclaredFragment)",
                                              outDef._id.c_str(), child.getName() );
                        }
                        else
                        {
                            context.addError( "ItemCatalog.UnknownFragment", "item '%#' has an unknown element <%#> (declared fragments: %#)", outDef._id.c_str(), child.getName(), StringUtil::join( kArrDeclaredFragment, ", " ) );
                        }
                        bValid = false;
                        continue;
                    }
                    if ( pType == nullptr )
                    {
                        if ( ContainerUtil::containsIf( outDef._listOpaqueFragment, [&]( const ItemDef::OpaqueFragment& opaque )
                        { return XMLNode::isSameName( opaque._elementName.c_str(), child.getName() ); } ) )
                        {
                            context.addError( "ItemCatalog.DuplicateFragment", "item '%#' has <%#> twice", outDef._id.c_str(), child.getName() );
                            bValid = false;
                            continue;
                        }
                        outDef._listOpaqueFragment.push_back( ItemDef::OpaqueFragment{ string( child.getName() ), child.toString() } );
                        continue;
                    }
                    if ( ContainerUtil::containsIf( outDef._listFragment, [&]( const ItemDef::FragmentSlot& slot )
                    { return slot._pType == pType; } ) )
                    {
                        context.addError( "ItemCatalog.DuplicateFragment", "item '%#' has <%#> twice", outDef._id.c_str(), pType->_pElementName );
                        bValid = false;
                        continue;
                    }
                    shared_ptr<const void> pValue = pType->_pfnRead( child, context );
                    if ( pValue == nullptr )
                    {
                        bValid = false; // 오류는 조각 읽기가 남겼다
                        continue;
                    }
                    outDef._listFragment.push_back( ItemDef::FragmentSlot{ pType, std::move( pValue ) } );
                }
                return bValid;
            }
        };
    } // namespace

    SW_DEFINE_REGISTRY( ItemFragmentRegistration::getEntries, LockedRegistrationList<const ItemFragmentRegistration>, RegistrationOrder::Insertion, TextCase::IgnoreCase )

    /** 격자 가방의 칸 수는 장르 키트(생존 공포)만 쓰지만 `GridInventory` 가 이 층에 있어 조각도 여기 둔다. */
    SW_STATIC_REGISTRATION( ItemFragmentRegistration, GridShape, ItemFragmentRegistration::of<ItemGridShape>() );

    bool ItemDef::hasTagUnder( TagID parentTag ) const
    {
        return ContainerUtil::containsIf( _listTag, [&]( const TagID& ownTag )
        { return ownTag.isSubtagOf( parentTag ); } );
    }

    string ItemDef::describeStatDelta( const ItemDef* pCurrent ) const
    {
        vector<StatValue> listDelta = _stats.getValues();
        if ( pCurrent != nullptr )
        {
            for ( const StatValue& worn : pCurrent->_stats.getValues() )
            {
                bool bFound = false;
                for ( StatValue& delta : listDelta )
                {
                    if ( delta._name != worn._name )
                        continue;
                    delta._value -= worn._value;
                    bFound = true;
                    break;
                }
                if ( bFound )
                    continue;
                StatValue lost;
                lost._name  = worn._name;
                lost._value = -worn._value;
                listDelta.push_back( lost );
            }
        }
        StringBuilder<constant::buffer::kMax256> builder;
        for ( const StatValue& delta : listDelta )
        {
            if ( delta._value == 0.0f )
                continue;
            builder.appendFormat( "%#%# %#%#", builder.view().empty() ? "" : ", ", delta._name.c_str(), delta._value > 0.0f ? "+" : "", delta._value );
        }
        return builder.toString();
    }

    bool ItemDef::canSocket( int32 socket, const ItemDef& socketed ) const
    {
        const bool bSocket = 0 <= socket && socket < static_cast<int32>( _listSocket.size() );
        return bSocket && socketed._socketType.empty() == false && _listSocket[static_cast<size_t>( socket )] == socketed._socketType;
    }

    int32 ItemCatalog::countEnhanceLevels( const ItemDef& def ) const
    {
        const EnhanceTableDef* pTable = _enhanceCatalog.find( def._enhanceTableID );
        return pTable != nullptr ? static_cast<int32>( pTable->_listLevel.size() ) : 0;
    }

    const EnhanceLevelDef* ItemCatalog::findEnhanceLevel( const ItemDef& def, int32 level ) const
    {
        const EnhanceTableDef* pTable = _enhanceCatalog.find( def._enhanceTableID );
        if ( pTable == nullptr )
            return nullptr;
        const bool bKnownLevel = 1 <= level && level <= static_cast<int32>( pTable->_listLevel.size() );
        return bKnownLevel ? &pTable->_listLevel[static_cast<size_t>( level - 1 )] : nullptr;
    }

    bool ItemCatalog::validateStatNames( vector_reference<const utf8* const> listName ) const
    {
        ValidationContext context( kXMLRootName );
        for ( const ItemDef& def : getAll() )
        {
            (void)def._stats.validateNames( listName, def._id.c_str(), context ); // 틀린 이름을 모두 적고 끝에서 판정한다
        }
        for ( const EnhanceTableDef& table : _enhanceCatalog.getAll() )
        {
            for ( const EnhanceLevelDef& level : table._listLevel )
            {
                (void)level._stats.validateNames( listName, table._id.c_str(), context );
            }
        }
        return context.report();
    }

    int32 ItemCatalog::getMaxStack( const hashed_string& id ) const
    {
        const ItemDef* pDef = find( id );
        return pDef != nullptr ? pDef->_maxStack : 1;
    }

    GridInventory::ShapeDelegate ItemCatalog::makeShapeLookup() const
    {
        const ItemCatalog* pCatalog = this;
        return SW_DELEGATE_LAMBDA( GridInventory::ShapeDelegate, [pCatalog]( const hashed_string& itemID, GridItemShape& outShape )
        {
            const ItemDef* pItem = pCatalog->find( itemID );
            if ( pItem == nullptr )
                return false;
            const ItemGridShape* pShape = pItem->findFragment<ItemGridShape>();
            outShape._width             = pShape != nullptr ? pShape->_width : 1;
            outShape._height            = pShape != nullptr ? pShape->_height : 1;
            outShape._maxStack          = pItem->_maxStack;
            return true;
        } );
    }

    ItemCatalog::ItemCatalog() = default;

    XMLElementReadResult ItemCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<ItemCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&ItemCatalog::loadItem>( "Item" ),
            Element::of<&ItemCatalog::loadEnhanceTable>( "EnhanceTable" ).uncounted(),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, _elementRows.with( kArrElement ) );
    }

    bool ItemCatalog::loadEnhanceTable( const XMLNode& node, ValidationContext& context )
    {
        auto [table, bValid] = XMLFields::readProperties<EnhanceTableDef>( node, context );
        for ( const XMLNode child : node.children() )
        {
            if ( child.isElement() == false )
                continue;
            if ( child.isNamed( "Level" ) == false )
            {
                context.addError( "ItemCatalog.UnknownEnhanceElement", "<EnhanceTable> has an unknown element <%#>", child.getName() );
                bValid = false;
                continue;
            }
            EnhanceLevelDef level;
            bValid = ItemCatalogInternal::readEnhanceLevel( child, level, context ) && bValid;
            table._listLevel.push_back( std::move( level ) );
        }
        if ( table._listLevel.empty() )
        {
            context.addError( "ItemCatalog.EnhanceTableEmpty", "enhance table '%#' has no <Level>", table._id.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( table, context, _enhanceCatalog );
    }

    bool ItemCatalog::loadItem( const XMLNode& node, ValidationContext& context )
    {

        // 적지 않은 칸은 ItemDef 의 초기값이다. 깨진 값 · 범위 밖 값 · 모르는 깨짐 정책은 그 아이템을 넣지 않는 오류다(자르지 않는다).
        auto [def, bValid] = XMLFields::readProperties<ItemDef>( node, context );
        if ( def._id.empty() )
            return false;
        const utf8* const pID = def._id.c_str();
        if ( def._name.empty() )
            def._name = pID;
        if ( def._maxDurability > 0.0f && def._maxStack > 1 )
        {
            // 칸마다 내구도가 따로라 겹칠 수 없다. 1 로 자르면 데이터의 겹침 수가 말없이 사라진다.
            context.addError( "ItemCatalog.DurabilityStacks", "item '%#' has durability and maxStack %# - an item with durability does not stack (maxStack 1)", pID, def._maxStack );
            bValid = false;
        }
        const XMLNode statNode = node.findChild( "Stats" );
        if ( statNode )
            bValid = def._stats.readAttributes( statNode, context ) && bValid;
        bValid = GameDataXML::readChildrenInto( node, "Requires", def._listEquipCondition, [&]( const XMLNode& needsNode, EquipmentCondition& outCondition )
        {
            return ItemCatalogInternal::readRequires( needsNode, outCondition, context, pID );
        } ) && bValid;
        bValid = def._salvage.readLines( node, "Salvage", context ) && bValid;
        bValid = GameDataXML::readChildrenInto( node, "Evolve", context, def._listEvolution ) && bValid;
        for ( const EvolutionDef& evolution : def._listEvolution )
        {
            bValid = ItemCatalogInternal::validateEvolution( def, evolution, context ) && bValid;
        }
        bValid = GameDataXML::readChildrenInto( node, "Option", context, def._listChoice ) && bValid;
        bValid = ItemCatalogInternal::validateOptionLines( def, context ) && bValid;
        bValid = ItemCatalogInternal::validateEquipmentParams( def, context ) && bValid;
        bValid = ItemCatalogInternal::readFragmentList( node, def, context ) && bValid;
        if ( bValid == false )
        {
            context.addError( "ItemCatalog.ItemInvalidFieldsSkipped", "item '%#' has invalid fields - skipped", pID );
            return false;
        }
        return GameDataXML::addUnique( def, context, *this );
    }

    /** @brief `ItemCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( Items, ItemCatalog, SW_GAME_API, ItemCatalog::kAssetType.withLoader( AssetTypeLoader::of<ItemCatalog>( MemoryTag::Game ) ) );
} // namespace sw

#include "ItemCatalog.cpp.gen.inl"
