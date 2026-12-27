#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/EquipmentSetCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief 함께 못 끼는 묶음(`<Exclusive items/>`)의 칸입니다. */
    REFLECT()
    struct EquipmentSetExclusiveParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "items" )
        vector<hashed_string> _listItem{}; ///< `items="a,b"`
    };

    namespace
    {
        struct EquipmentSetCatalogInternal
        {

            /** @brief `<Piece>` 하나를 읽어 @p inoutListPiece 에 더합니다(세트 · 체형 변형이 함께 쓴다). 한 목록의 같은 슬롯 둘은 오류로 남는다(뒤 것이 말없이 이기지 않게). */
            static void readPieceInto( const XMLNode& node, vector<EquipmentSetPieceDef>& inoutListPiece, ValidationContext& context, const XMLSourceText& source, const hashed_string& setID )
            {
                const EquipmentSetPieceDef piece = GameDataXML::readDef<EquipmentSetPieceDef>( node, source, context )._value; // 오류는 보고서에 쌓인다
                if ( piece._slot.empty() || piece._listItem.empty() )
                {
                    context.addError( "Appearance.SetPieceShape", "%#: set '%#' <Piece> needs a slot and items", source._path, setID.c_str() );
                    return;
                }
                (void)GameDataXML::addUnique<&EquipmentSetPieceDef::_slot>( piece, node, source, context, inoutListPiece, setID.c_str() );
            }

            static bool hasPieceSlot( const vector<EquipmentSetPieceDef>& listPiece, const hashed_string& slot )
            {
                return VectorUtil::containsBy<&EquipmentSetPieceDef::_slot>( listPiece, slot );
            }

            /** @brief `<Bonus>` 하나를 읽어 @p inoutListBonus 에 더합니다(세트 · 태그 수 효과가 함께 쓴다). @p pOwner 는 오류 글에 적는 주인(세트 id · 태그)입니다. */
            static void readBonusInto( const XMLNode& node, vector<EquipmentSetBonusDef>& inoutListBonus, ValidationContext& context, const XMLSourceText& source, const utf8* pOwner )
            {
                EquipmentSetBonusDef bonus = GameDataXML::readDef<EquipmentSetBonusDef>( node, source, context )._value;
                if ( bonus._listEffect.empty() )
                    context.addError( "Appearance.SetBonusShape", "%#: '%#' <Bonus> needs effects", source._path, pOwner );
                inoutListBonus.push_back( std::move( bonus ) );
            }

            /** @brief 낀 장비(빈 칸 · 숨김 칸 제외) 가운데 @p tag 나 그 하위 태그를 단 것의 수입니다. */
            static int32 countWornTag( const vector<EquipmentSlot>& listSlot, const ItemCatalog& catalog, TagID tag )
            {
                return ContainerUtil::countIf( listSlot, [&catalog, tag]( const EquipmentSlot& slot )
                {
                    const bool     bWorn = slot._item.isEmpty() == false && slot._bSuppressed == SW_FALSE;
                    const ItemDef* pDef  = bWorn ? catalog.find( slot._item._itemID ) : nullptr;
                    return pDef != nullptr && pDef->hasTagUnder( tag );
                } );
            }

            /** @brief 모은 수 @p count 가 채운 단계의 이펙트를 출처 `<pKind>:<pName>/<단계 개수>` 로 더합니다. */
            static void appendReachedEffects( const vector<EquipmentSetBonusDef>& listBonus, int32 count, const utf8* pKind, const utf8* pName, vector<EquipmentWornEffect>& outListEffect )
            {
                CountTierUtil::forEachReached( listBonus, count, [&]( const EquipmentSetBonusDef& bonus )
                {
                    StringBuilder<constant::buffer::kMax128> sourceName;
                    sourceName.appendFormat( "%#:%#/%#", pKind, pName, bonus._count );
                    const hashed_string sourceID( sourceName.c_str() );
                    for ( const CatalogKey<AbilityEffectDef>& effect : bonus._listEffect )
                    {
                        outListEffect.push_back( EquipmentWornEffect{ effect.key(), sourceID } );
                    }
                } );
            }

            /** @brief 태그 수 효과(`<TagSet tag>`)의 `<Bonus>` 를 읽는 쪽입니다. */
            struct TagSetReader
            {
                EquipmentTagSetDef&  _tagSet;
                const XMLSourceText& _source;

                bool readBonus( const XMLNode& node, ValidationContext& context )
                {
                    EquipmentSetCatalogInternal::readBonusInto( node, _tagSet._listBonus, context, _source, _tagSet._tag.c_str() );
                    return true;
                }
            };

            /** @brief 체형 변형(`<Variant bodyType>`)의 `<Piece>` 를 읽는 쪽입니다. */
            struct VariantReader
            {
                EquipmentSetVariantDef& _variant;
                const hashed_string&    _uniqueID;
                const XMLSourceText&    _source;

                bool readPiece( const XMLNode& node, ValidationContext& context )
                {
                    EquipmentSetCatalogInternal::readPieceInto( node, _variant._listPiece, context, _source, _uniqueID );
                    return true;
                }
            };

            /** @brief 세트 하나의 자식(`<Piece>` · `<Variant>` · `<Complete>`)을 읽는 쪽입니다. 오류는 문맥에 남아 로드가 지므로 줄은 늘 true 다. */
            struct SetReader
            {
                EquipmentSetDef&     _set;
                const XMLSourceText& _source;

                bool readPiece( const XMLNode& node, ValidationContext& context )
                {
                    EquipmentSetCatalogInternal::readPieceInto( node, _set._listPiece, context, _source, _set._id );
                    return true;
                }
                bool readVariant( const XMLNode& node, ValidationContext& context )
                {
                    EquipmentSetVariantDef variant = GameDataXML::readDef<EquipmentSetVariantDef>( node, _source, context )._value;
                    if ( variant._bodyType.empty() )
                        context.addError( "Appearance.SetVariantNoBodyType", "%#: set '%#' <Variant> without a bodyType", _source._path, _set._id.c_str() );
                    else if ( VectorUtil::containsBy<&EquipmentSetVariantDef::_bodyType>( _set._listVariant, variant._bodyType ) )
                        context.addError( "Appearance.SetVariantDuplicate", "%#: 세트 '%#' 에 체형 '%#' 의 <Variant> 가 둘이다", _source._path, _set._id.c_str(), variant._bodyType.c_str() );
                    using Element                          = XMLCatalogElement<VariantReader>;
                    static constexpr Element kArrElement[] = {
                        Element::of<&VariantReader::readPiece>( "Piece" ),
                    };
                    VariantReader reader{ variant, _set._id, _source };
                    (void)XMLElementReadResult::readChildren( reader, node, context, kArrElement, _source ); // 오류는 모두 context 에 있다
                    _set._listVariant.push_back( variant );
                    return true;
                }
                bool readComplete( const XMLNode& node, ValidationContext& context )
                {
                    EquipmentSetCompleteParams complete = GameDataXML::readDef<EquipmentSetCompleteParams>( node, _source, context )._value;
                    _set._completeVisual                = complete._visual;
                    _set._listCompleteSlot              = std::move( complete._listSlot );
                    if ( _set._completeVisual.empty() || _set._listCompleteSlot.empty() )
                        context.addError( "Appearance.SetCompleteShape", "%#: set '%#' <Complete> needs a visual and slots", _source._path, _set._id.c_str() );
                    return true;
                }
                bool readBonus( const XMLNode& node, ValidationContext& context )
                {
                    EquipmentSetCatalogInternal::readBonusInto( node, _set._listBonus, context, _source, _set._id.c_str() );
                    return true;
                }
            };

            /** @brief 루트의 `<Set>` · `<Exclusive>` · `<TagSet>` 을 읽는 쪽입니다. */
            struct RootReader
            {
                XMLCatalogEntryReader<EquipmentSetDef> _entry;
                vector<vector<hashed_string>>&         _listExclusive;
                vector<EquipmentTagSetDef>&            _listTagSet;

                bool readSet( const XMLNode& node, ValidationContext& context ) { return readEntry( _entry, node, context ); }
                /** @brief `<TagSet>` 하나를 읽습니다. 줄은 늘 true 다(오류는 문맥에 남아 로드가 진다). 단계의 개수 검사는 아이템 표를 아는 `AppearanceDatabase` 가 한다. */
                bool readTagSet( const XMLNode& node, ValidationContext& context )
                {
                    const XMLSourceText& source = _entry._source;
                    EquipmentTagSetDef   tagSet = GameDataXML::readDef<EquipmentTagSetDef>( node, source, context )._value;
                    if ( tagSet._tag.empty() )
                        return true; // 빠졌거나 선언되지 않은 태그는 위 읽기가 보고서에 남겼다
                    using Element                          = XMLCatalogElement<TagSetReader>;
                    static constexpr Element kArrElement[] = {
                        Element::of<&TagSetReader::readBonus>( "Bonus" ),
                    };
                    TagSetReader tagSetReader{ tagSet, source };
                    (void)XMLElementReadResult::readChildren( tagSetReader, node, context, kArrElement, source ); // 오류는 모두 context 에 있다
                    if ( tagSet._listBonus.empty() )
                        context.addError( "Appearance.TagSetNoBonus", "%#: <TagSet tag=\"%#\"> 에 <Bonus> 가 없다", source._path, tagSet._tag.c_str() );
                    (void)GameDataXML::addUnique<&EquipmentTagSetDef::_tag>( tagSet, node, source, context, _listTagSet, "EquipmentSetCatalog" ); // 같은 태그 둘은 더하지 않고 오류로 남는다
                    return true;
                }
                bool readExclusive( const XMLNode& node, ValidationContext& context )
                {
                    EquipmentSetExclusiveParams exclusive = GameDataXML::readDef<EquipmentSetExclusiveParams>( node, _entry._source, context )._value;
                    if ( exclusive._listItem.size() < 2 )
                        context.addError( "Appearance.ExclusiveShape", "%#: <Exclusive> needs two items or more", _entry._source._path );
                    else
                        _listExclusive.push_back( std::move( exclusive._listItem ) );
                    return true;
                }
            };

            /** @brief `<Set>` 하나를 읽어 카탈로그에 더합니다. 줄은 늘 true 다(위와 같은 까닭). */
            static bool readEntry( XMLCatalogEntryReader<EquipmentSetDef>& reader, const XMLNode& node, ValidationContext& context )
            {
                const XMLSourceText& source = reader._source;
                EquipmentSetDef      def    = GameDataXML::readDef<EquipmentSetDef>( node, source, context )._value;
                if ( def._id.empty() )
                    return true; // 빠진 id 는 위 읽기가 보고서에 남겼다
                // 완성 외형은 하나다. 두 번 적으면 표가 알린다(뒤의 것이 앞의 슬롯 목록에 섞이지 않게).
                using Element                          = XMLCatalogElement<SetReader>;
                static constexpr Element kArrElement[] = {
                    Element::of<&SetReader::readPiece>( "Piece" ),
                    Element::of<&SetReader::readVariant>( "Variant" ),
                    Element::of<&SetReader::readComplete>( "Complete" ).once(),
                    Element::of<&SetReader::readBonus>( "Bonus" ),
                };
                SetReader setReader{ def, source };
                (void)XMLElementReadResult::readChildren( setReader, node, context, kArrElement, source ); // 오류는 모두 context 에 있다
                if ( def._listPiece.empty() )
                    context.addError( "Appearance.SetNoPiece", "%#: set '%#' has no <Piece>", source._path, def._id.c_str() );
                for ( const EquipmentSetVariantDef& variant : def._listVariant )
                {
                    for ( const EquipmentSetPieceDef& piece : variant._listPiece )
                    {
                        if ( hasPieceSlot( def._listPiece, piece._slot ) == false )
                            context.addError( "Appearance.SetVariantSlotUnknown", "%#: set '%#' variant '%#' replaces slot '%#' the set has no piece for", source._path, def._id.c_str(), variant._bodyType.c_str(), piece._slot.c_str() );
                    }
                }
                for ( const hashed_string& slot : def._listCompleteSlot )
                {
                    if ( hasPieceSlot( def._listPiece, slot ) == false )
                        context.addError( "Appearance.SetCompleteSlotUnknown", "%#: set '%#' <Complete> names slot '%#' the set has no piece for", source._path, def._id.c_str(), slot.c_str() );
                }
                CountTierUtil::forEachProblem( def._listBonus, static_cast<int32>( def._listPiece.size() ), [&]( const EquipmentSetBonusDef& bonus, const utf8* pReason )
                { context.addError( "Appearance.SetBonusTier", "%#: 세트 '%#' 의 <Bonus count=\"%#\">: %#", source._path, def._id.c_str(), bonus._count, pReason ); } );
                (void)GameDataXML::addUnique( def, node, source, context, reader._catalog ); // 겹친 id 는 더하지 않고 오류로 남는다
                return true;
            }
        };
    } // namespace

    bool EquipmentSetCatalog::load( const XMLNode& root, ValidationContext& context, const XMLSourceText& source )
    {
        clear();
        const size_t errorCountBefore = context.getIssues().size();
        GameDataXML::reportRootAttributes( root, source, context );
        using RootReader                       = EquipmentSetCatalogInternal::RootReader;
        using Element                          = XMLCatalogElement<RootReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&RootReader::readSet>( "Set" ),
            Element::of<&RootReader::readExclusive>( "Exclusive" ),
            Element::of<&RootReader::readTagSet>( "TagSet" ),
        };
        RootReader reader{
            XMLCatalogEntryReader<EquipmentSetDef>{ _setCatalog, source },
            _listExclusive,
            _listTagSet
        };
        (void)XMLElementReadResult::readChildren( reader, root, context, kArrElement, source ); // 오류는 모두 context 에 있다
        return context.getIssues().size() == errorCountBefore;
    }

    bool EquipmentSetCatalog::isExclusive( const hashed_string& itemA, const hashed_string& itemB ) const
    {
        if ( itemA == itemB )
            return false;
        return ContainerUtil::containsIf( _listExclusive, [&]( const vector<hashed_string>& listItem )
        { return VectorUtil::contains( listItem, itemA ) && VectorUtil::contains( listItem, itemB ); } );
    }

    void EquipmentSetCatalog::collectBonusEffects( const vector<EquipmentSlot>& listSlot, const hashed_string& bodyType, const ItemCatalog& catalog, vector<EquipmentWornEffect>& outListEffect ) const
    {
        for ( const EquipmentSetDef& set : _setCatalog.getAll() )
        {
            if ( set._listBonus.empty() )
                continue;
            const int32 wornCount = computeProgress( set._id, listSlot, bodyType )._equippedCount;
            EquipmentSetCatalogInternal::appendReachedEffects( set._listBonus, wornCount, "set", set._id.c_str(), outListEffect );
        }
        for ( const EquipmentTagSetDef& tagSet : _listTagSet )
        {
            const int32 wornCount = EquipmentSetCatalogInternal::countWornTag( listSlot, catalog, tagSet._tag );
            EquipmentSetCatalogInternal::appendReachedEffects( tagSet._listBonus, wornCount, "tag", tagSet._tag.c_str(), outListEffect );
        }
    }

    void EquipmentSetCatalog::computePieces( const EquipmentSetDef& def, const hashed_string& bodyType, vector<EquipmentSetPieceDef>& outListPiece ) const
    {
        outListPiece = def._listPiece;
        if ( bodyType.empty() )
            return;
        // 체형마다 변형은 하나, 변형 조각의 슬롯은 세트 조각에 있다(둘 다 로드가 본다).
        const EquipmentSetVariantDef* pVariant = VectorUtil::findBy<&EquipmentSetVariantDef::_bodyType>( def._listVariant, bodyType );
        if ( pVariant == nullptr )
            return;
        for ( const EquipmentSetPieceDef& replacement : pVariant->_listPiece )
        {
            EquipmentSetPieceDef* pPiece = VectorUtil::findBy<&EquipmentSetPieceDef::_slot>( outListPiece, replacement._slot );
            if ( pPiece != nullptr )
                pPiece->_listItem = replacement._listItem;
        }
    }

    EquipmentSetProgress EquipmentSetCatalog::computeProgress( const hashed_string& setID, const vector<EquipmentSlot>& listSlot, const hashed_string& bodyType ) const
    {
        const EquipmentSetDef* pDef = findSet( setID );
        if ( pDef == nullptr )
            return EquipmentSetProgress{};
        return computeProgressWith( *pDef, bodyType, [&listSlot]( const hashed_string& slot )
        {
            const EquipmentSlot* pSlot = VectorUtil::findBy<&EquipmentSlot::_name>( listSlot, slot );
            const bool           bWorn = pSlot != nullptr && pSlot->_item.isEmpty() == false && pSlot->_bSuppressed == SW_FALSE;
            return bWorn ? pSlot->_item._itemID : hashed_string{};
        } );
    }

    void EquipmentSetCatalog::collectSetItems( const hashed_string& setID, vector<hashed_string>& outListItemID ) const
    {
        const EquipmentSetDef* pDef = findSet( setID );
        if ( pDef == nullptr )
            return;
        for ( const EquipmentSetPieceDef& piece : pDef->_listPiece )
        {
            outListItemID.insert( outListItemID.end(), piece._listItem.begin(), piece._listItem.end() );
        }
        for ( const EquipmentSetVariantDef& variant : pDef->_listVariant )
        {
            for ( const EquipmentSetPieceDef& piece : variant._listPiece )
            {
                outListItemID.insert( outListItemID.end(), piece._listItem.begin(), piece._listItem.end() );
            }
        }
    }
} // namespace sw

#include "EquipmentSetCatalog.cpp.gen.inl"
