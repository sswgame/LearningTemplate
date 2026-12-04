#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/EquipmentSetCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogReadResult.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceXMLUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct EquipmentSetCatalogInternal
        {

            [[nodiscard]] static bool readPiece( const XMLNode& node, EquipmentSetPieceDef& outPiece, ValidationContext& context, string_view sourceName, const hashed_string& setID )
            {
                outPiece = AppearanceXMLUtil::readProperties<EquipmentSetPieceDef>( node, context, sourceName, { "items" } )._value; // 오류는 보고서에 쌓인다
                AppearanceXMLUtil::readNameList( node, "items", outPiece._listItem, context );
                if ( outPiece._slot.empty() || outPiece._listItem.empty() )
                {
                    context.addError( "Appearance.SetPieceShape", "%#: set '%#' <Piece> needs a slot and items", sourceName, setID.c_str() );
                    return false;
                }
                return true;
            }

            static bool hasPieceSlot( const vector<EquipmentSetPieceDef>& listPiece, const hashed_string& slot )
            {
                return VectorUtil::containsBy<&EquipmentSetPieceDef::_slot>( listPiece, slot );
            }

            /** @brief 체형 변형(`<Variant bodyType>`)의 `<Piece>` 를 읽는 쪽입니다. */
            struct VariantReader
            {
                EquipmentSetVariantDef& _variant;
                const hashed_string&    _setID;
                string_view             _sourceName;

                bool readPiece( const XMLNode& node, ValidationContext& context )
                {
                    EquipmentSetPieceDef piece;
                    if ( EquipmentSetCatalogInternal::readPiece( node, piece, context, _sourceName, _setID ) )
                        _variant._listPiece.push_back( piece );
                    return true;
                }
            };

            /** @brief 세트 하나의 자식(`<Piece>` · `<Variant>` · `<Complete>`)을 읽는 쪽입니다. 오류는 문맥에 남아 로드가 지므로 줄은 늘 true 다. */
            struct SetReader
            {
                EquipmentSetDef& _set;
                string_view      _sourceName;

                bool readPiece( const XMLNode& node, ValidationContext& context )
                {
                    EquipmentSetPieceDef piece;
                    if ( EquipmentSetCatalogInternal::readPiece( node, piece, context, _sourceName, _set._id ) == false )
                        return true;
                    if ( hasPieceSlot( _set._listPiece, piece._slot ) )
                        context.addError( "Appearance.SetPieceRepeated", "%#: set '%#' has two pieces for slot '%#'", _sourceName, _set._id.c_str(), piece._slot.c_str() );
                    else
                        _set._listPiece.push_back( piece );
                    return true;
                }
                bool readVariant( const XMLNode& node, ValidationContext& context )
                {
                    EquipmentSetVariantDef variant = AppearanceXMLUtil::readProperties<EquipmentSetVariantDef>( node, context, _sourceName )._value;
                    if ( variant._bodyType.empty() )
                        context.addError( "Appearance.SetVariantNoBodyType", "%#: set '%#' <Variant> without a bodyType", _sourceName, _set._id.c_str() );
                    using Element                          = XMLCatalogElement<VariantReader>;
                    static constexpr Element kArrElement[] = {
                        Element::of<&VariantReader::readPiece>( "Piece" ),
                    };
                    VariantReader reader{ variant, _set._id, _sourceName };
                    (void)XMLCatalogReadResult::readChildren( reader, node, context, kArrElement, { _sourceName } );
                    _set._listVariant.push_back( variant );
                    return true;
                }
                bool readComplete( const XMLNode& node, ValidationContext& context )
                {
                    EquipmentSetCompleteParams complete = AppearanceXMLUtil::readProperties<EquipmentSetCompleteParams>( node, context, _sourceName, { "slots" } )._value;
                    _set._completeVisual                = complete._visual;
                    AppearanceXMLUtil::readNameList( node, "slots", _set._listCompleteSlot, context );
                    if ( _set._completeVisual.empty() || _set._listCompleteSlot.empty() )
                        context.addError( "Appearance.SetCompleteShape", "%#: set '%#' <Complete> needs a visual and slots", _sourceName, _set._id.c_str() );
                    return true;
                }
            };
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool EquipmentSetCatalog::load( const XMLNode& root, ValidationContext& context, string_view sourceName )
    {
        clear();
        const size_t errorCountBefore = context.getIssues().size();
        (void)AppearanceXMLUtil::reportUnknownAttributes( root, nullptr, 0, context, sourceName );
        /** 비공개 목록에 더하므로 함수 안의 형식으로 둔다. */
        struct CatalogReader
        {
            EquipmentSetCatalog& _catalog;
            string_view          _sourceName;

            bool readSet( const XMLNode& node, ValidationContext& context )
            {
                EquipmentSetDef def = AppearanceXMLUtil::readProperties<EquipmentSetDef>( node, context, _sourceName )._value;
                if ( def._id.empty() )
                    return true; // 빠진 id 는 위 읽기가 보고서에 남겼다
                if ( _catalog.findSet( def._id ) != nullptr )
                {
                    context.addError( "Appearance.IDDuplicate", "%#: <Set> has a duplicate id '%#'", _sourceName, def._id.c_str() );
                    return true;
                }
                // 완성 외형은 하나다. 두 번 적으면 표가 알린다(뒤의 것이 앞의 슬롯 목록에 섞이지 않게).
                using Element                          = XMLCatalogElement<EquipmentSetCatalogInternal::SetReader>;
                static constexpr Element kArrElement[] = {
                    Element::of<&EquipmentSetCatalogInternal::SetReader::readPiece>( "Piece" ),
                    Element::of<&EquipmentSetCatalogInternal::SetReader::readVariant>( "Variant" ),
                    Element::of<&EquipmentSetCatalogInternal::SetReader::readComplete>( "Complete" ).once(),
                };
                EquipmentSetCatalogInternal::SetReader reader{ def, _sourceName };
                (void)XMLCatalogReadResult::readChildren( reader, node, context, kArrElement, { _sourceName } );
                if ( def._listPiece.empty() )
                    context.addError( "Appearance.SetNoPiece", "%#: set '%#' has no <Piece>", _sourceName, def._id.c_str() );
                for ( const EquipmentSetVariantDef& variant : def._listVariant )
                {
                    for ( const EquipmentSetPieceDef& piece : variant._listPiece )
                    {
                        if ( EquipmentSetCatalogInternal::hasPieceSlot( def._listPiece, piece._slot ) == false )
                            context.addError( "Appearance.SetVariantSlotUnknown", "%#: set '%#' variant '%#' replaces slot '%#' the set has no piece for", _sourceName, def._id.c_str(), variant._bodyType.c_str(), piece._slot.c_str() );
                    }
                }
                for ( const hashed_string& slot : def._listCompleteSlot )
                {
                    if ( EquipmentSetCatalogInternal::hasPieceSlot( def._listPiece, slot ) == false )
                        context.addError( "Appearance.SetCompleteSlotUnknown", "%#: set '%#' <Complete> names slot '%#' the set has no piece for", _sourceName, def._id.c_str(), slot.c_str() );
                }
                _catalog._listSet.push_back( def );
                return true;
            }
        };
        using Element                          = XMLCatalogElement<CatalogReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&CatalogReader::readSet>( "Set" ),
        };
        CatalogReader reader{ *this, sourceName };
        (void)XMLCatalogReadResult::readChildren( reader, root, context, kArrElement, { sourceName } );
        return context.getIssues().size() == errorCountBefore;
    }

    const EquipmentSetDef* EquipmentSetCatalog::findSet( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&EquipmentSetDef::_id>( _listSet, id );
    }

    void EquipmentSetCatalog::computePieces( const EquipmentSetDef& def, const hashed_string& bodyType, vector<EquipmentSetPieceDef>& outListPiece ) const
    {
        outListPiece = def._listPiece;
        if ( bodyType.empty() )
            return;
        for ( const EquipmentSetVariantDef& variant : def._listVariant )
        {
            if ( variant._bodyType != bodyType )
                continue;
            for ( const EquipmentSetPieceDef& replacement : variant._listPiece )
            {
                for ( EquipmentSetPieceDef& piece : outListPiece )
                {
                    if ( piece._slot == replacement._slot )
                        piece._listItem = replacement._listItem;
                }
            }
        }
    }

    EquipmentSetProgress EquipmentSetCatalog::computeProgress( const hashed_string& setID, const vector<EquipmentSlot>& listSlot, const hashed_string& bodyType ) const
    {
        const EquipmentSetDef* pDef = findSet( setID );
        if ( pDef == nullptr )
            return EquipmentSetProgress{};
        return computeProgressWith( *pDef, bodyType, [&]( const hashed_string& slot )
        {
            for ( const EquipmentSlot& equipSlot : listSlot )
            {
                if ( equipSlot._name == slot )
                    return equipSlot._item.isEmpty() || equipSlot._bSuppressed == SW_TRUE ? hashed_string{} : equipSlot._item._itemID;
            }
            return hashed_string{};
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
