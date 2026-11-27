#include "pch.h"

#include "GameFramework/Runtime/Gameplay/Appearance/EquipmentSetCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "GameFramework/Runtime/Gameplay/Appearance/AppearanceXMLUtil.h"
#include "GameFramework/Runtime/Gameplay/Inventory/Equipment.h"

namespace sw
{
    namespace
    {
        struct EquipmentSetCatalogInternal
        {

            [[nodiscard]] static bool readPiece( const XMLNode& node, EquipmentSetPieceDef& outPiece, ValidationContext& context, string_view sourceName, const hashed_string& setID )
            {
                (void)AppearanceXMLUtil::readProperties( node, outPiece, context, sourceName, { "items" } ); // 오류는 보고서에 쌓인다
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
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool EquipmentSetCatalog::loadFromXML( const XMLNode& root, ValidationContext& context, string_view sourceName )
    {
        clear();
        const size_t errorCountBefore = context.getIssues().size();
        (void)AppearanceXMLUtil::reportUnknownAttributes( root, nullptr, 0, context, sourceName );
        for ( XMLNode setNode = root.findChild(); setNode; setNode = setNode.findNextSibling() )
        {
            if ( StringUtil::equals( setNode.getName(), "Set" ) == false )
            {
                AppearanceXMLUtil::reportUnknownChild( root, setNode, context, sourceName );
                continue;
            }
            EquipmentSetDef def;
            (void)AppearanceXMLUtil::readProperties( setNode, def, context, sourceName );
            if ( def._id.empty() )
                continue; // 빠진 id 는 위 읽기가 보고서에 남겼다
            if ( findSet( def._id ) != nullptr )
            {
                context.addError( "Appearance.IDDuplicate", "%#: <Set> has a duplicate id '%#'", sourceName, def._id.c_str() );
                continue;
            }
            for ( XMLNode child = setNode.findChild(); child; child = child.findNextSibling() )
            {
                const utf8* pName = child.getName();
                if ( StringUtil::equals( pName, "Piece" ) )
                {
                    EquipmentSetPieceDef piece;
                    if ( EquipmentSetCatalogInternal::readPiece( child, piece, context, sourceName, def._id ) == false )
                        continue;
                    if ( EquipmentSetCatalogInternal::hasPieceSlot( def._listPiece, piece._slot ) )
                        context.addError( "Appearance.SetPieceRepeated", "%#: set '%#' has two pieces for slot '%#'", sourceName, def._id.c_str(), piece._slot.c_str() );
                    else
                        def._listPiece.push_back( piece );
                }
                else if ( StringUtil::equals( pName, "Variant" ) )
                {
                    EquipmentSetVariantDef variant;
                    (void)AppearanceXMLUtil::readProperties( child, variant, context, sourceName );
                    if ( variant._bodyType.empty() )
                        context.addError( "Appearance.SetVariantNoBodyType", "%#: set '%#' <Variant> without a bodyType", sourceName, def._id.c_str() );
                    for ( XMLNode pieceNode = child.findChild(); pieceNode; pieceNode = pieceNode.findNextSibling() )
                    {
                        EquipmentSetPieceDef piece;
                        if ( StringUtil::equals( pieceNode.getName(), "Piece" ) == false )
                            AppearanceXMLUtil::reportUnknownChild( child, pieceNode, context, sourceName );
                        else if ( EquipmentSetCatalogInternal::readPiece( pieceNode, piece, context, sourceName, def._id ) )
                            variant._listPiece.push_back( piece );
                    }
                    def._listVariant.push_back( variant );
                }
                else if ( StringUtil::equals( pName, "Complete" ) )
                {
                    EquipmentSetCompleteParams complete;
                    (void)AppearanceXMLUtil::readProperties( child, complete, context, sourceName, { "slots" } );
                    def._completeVisual = complete._visual;
                    AppearanceXMLUtil::readNameList( child, "slots", def._listCompleteSlot, context );
                    if ( def._completeVisual.empty() || def._listCompleteSlot.empty() )
                        context.addError( "Appearance.SetCompleteShape", "%#: set '%#' <Complete> needs a visual and slots", sourceName, def._id.c_str() );
                }
                else
                {
                    AppearanceXMLUtil::reportUnknownChild( setNode, child, context, sourceName );
                }
            }
            if ( def._listPiece.empty() )
                context.addError( "Appearance.SetNoPiece", "%#: set '%#' has no <Piece>", sourceName, def._id.c_str() );
            for ( const EquipmentSetVariantDef& variant : def._listVariant )
            {
                for ( const EquipmentSetPieceDef& piece : variant._listPiece )
                {
                    if ( EquipmentSetCatalogInternal::hasPieceSlot( def._listPiece, piece._slot ) == false )
                        context.addError( "Appearance.SetVariantSlotUnknown", "%#: set '%#' variant '%#' replaces slot '%#' the set has no piece for", sourceName, def._id.c_str(), variant._bodyType.c_str(), piece._slot.c_str() );
                }
            }
            for ( const hashed_string& slot : def._listCompleteSlot )
            {
                if ( EquipmentSetCatalogInternal::hasPieceSlot( def._listPiece, slot ) == false )
                    context.addError( "Appearance.SetCompleteSlotUnknown", "%#: set '%#' <Complete> names slot '%#' the set has no piece for", sourceName, def._id.c_str(), slot.c_str() );
            }
            _listSet.push_back( def );
        }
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
