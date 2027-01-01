#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Character/Model/CharacterCatalogEditModel.h"

#include "Editor/Base/Workspace/Asset/CatalogXMLText.h"

#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Gameplay/Character/CharacterSpawner.h"

namespace sw::editor
{
    CharacterCatalogEditModel::CharacterCatalogEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogRuntimeEditModel<CharacterCatalog>{ stack, std::move( readInteraction ) }
        , _listCharacter{}
        , _previewSeed{ 1 }
    {
    }

    const CharacterDef* CharacterCatalogEditModel::findDef( uint32 row ) const
    {
        return row < _listCharacter.size() ? _runtime.find( _listCharacter[row]._id ) : nullptr;
    }

    void CharacterCatalogEditModel::rebuildRows()
    {
        _listCharacter.clear();
        if ( isRuntimeLoaded() == false )
            return;
        const string  idName        = XMLFields::getFieldAttributeName( &CharacterDef::_id );
        const string  scaleName     = XMLFields::getFieldAttributeName( &CharacterDef::_scale );
        const string  equipmentName = XMLFields::getFieldAttributeName( &CharacterDef::_listEquipment );
        const string  slotName      = XMLFields::getFieldAttributeName( &CharacterEquipmentDef::_slot );
        vector<int32> listElement;
        vector<int32> listChild;
        collectChildren( getDocument().getParsed().getRootIndex(), CharacterCatalog::kCharacterElement, listElement );
        for ( const int32 element : listElement )
        {
            const CatalogXMLElement&  written = *findElement( element );
            const CharacterDef* const pDef    = _runtime.find( hashed_string{ written.getAttributeValue( idName ) } );
            if ( pDef == nullptr )
                continue;
            Row row{};
            row._id                          = pDef->_id;
            row._element                     = element;
            row._base                        = string( written.getAttributeValue( AssetXMLFormat::kBaseAttribute ) );
            optional<CharacterRecord> record = CharacterRecord::tryRoll( _runtime, *pDef, _previewSeed );
            if ( record.has_value() )
            {
                row._previewScale         = record->_identity._scale;
                row._listPreviewEquipment = std::move( record->_listEquipment );
            }
            collectChildren( element, scaleName, listChild );
            if ( listChild.empty() == false )
                row._scaleElement = listChild.front();
            collectChildren( element, equipmentName, listChild );
            for ( const CharacterEquipmentDef& equipment : pDef->_listEquipment )
            {
                optional<int32> found;
                for ( const int32 child : listChild )
                {
                    if ( hashed_string{ findElement( child )->getAttributeValue( slotName ) } == equipment._slot )
                        found = child;
                }
                row._listEquipmentElement.push_back( found );
            }
            _listCharacter.push_back( std::move( row ) );
        }
    }

    bool CharacterCatalogEditModel::addCharacter( uint32 row )
    {
        if ( row >= _listCharacter.size() )
            return false;
        const string  idName = XMLFields::getFieldAttributeName( &CharacterDef::_id );
        vector<int32> listElement;
        collectChildren( getDocument().getParsed().getRootIndex(), CharacterCatalog::kCharacterElement, listElement );
        string copyBase = _listCharacter[row]._id.c_str();
        copyBase += "_copy";
        return duplicateElement( _listCharacter[row]._element, {
                                                                   CatalogXMLNewAttribute{ idName, makeUniqueText( listElement, idName, copyBase ) }
        } );
    }

    bool CharacterCatalogEditModel::removeCharacter( uint32 row )
    {
        return row < _listCharacter.size() && removeElement( _listCharacter[row]._element );
    }

    bool CharacterCatalogEditModel::overrideScale( uint32 row )
    {
        const CharacterDef* const pDef = findDef( row );
        if ( pDef == nullptr || _listCharacter[row]._scaleElement.has_value() )
            return false;
        return addElement( _listCharacter[row]._element, XMLFields::getFieldAttributeName( &CharacterDef::_scale ),
                           { makeNumber( XMLFields::getFieldAttributeName( &CharacterScaleRange::_min ), pDef->_scale._min ),
                             makeNumber( XMLFields::getFieldAttributeName( &CharacterScaleRange::_max ), pDef->_scale._max ) } );
    }

    bool CharacterCatalogEditModel::overrideEquipment( uint32 row, uint32 index )
    {
        const CharacterDef* const pDef   = findDef( row );
        const bool                bFound = pDef != nullptr && index < _listCharacter[row]._listEquipmentElement.size();
        if ( bFound == false || _listCharacter[row]._listEquipmentElement[index].has_value() )
            return false;
        return addElement( _listCharacter[row]._element, XMLFields::getFieldAttributeName( &CharacterDef::_listEquipment ),
                           {
                               CatalogXMLNewAttribute{ XMLFields::getFieldAttributeName( &CharacterEquipmentDef::_slot ), pDef->_listEquipment[index]._slot.c_str() }
        } );
    }

    void CharacterCatalogEditModel::reroll()
    {
        _previewSeed = _previewSeed + 1 != 0 ? _previewSeed + 1 : 1;
        refreshRows();
    }
} // namespace sw::editor
