#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/AppearanceEditModel.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CharacterAppearanceCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CustomizationSchemaDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/ResolvedAppearance.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/UserAppearancePresetStore.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

namespace sw::editor
{
    namespace
    {
        struct AppearanceEditModelInternal
        {
            static AppearanceSlotRequest* findSlot( AppearanceSelection& selection, const hashed_string& slot )
            {
                return VectorUtil::findBy<&AppearanceSlotRequest::_slot>( selection._listSlot, slot );
            }

            /** @brief 슬롯 @p slot 에 @p itemID 를 넣는다. 요청이 없으면 맨 뒤에 더한다. 선택이 달라졌으면 true 이다. */
            static bool assignSlotItem( AppearanceSelection& selection, const hashed_string& slot, const hashed_string& itemID )
            {
                AppearanceSlotRequest* pExisting = findSlot( selection, slot );
                if ( pExisting != nullptr )
                {
                    const bool bChanged = ( pExisting->_itemID == itemID ) == false;
                    pExisting->_itemID  = itemID;
                    return bChanged;
                }
                AppearanceSlotRequest request;
                request._slot   = slot;
                request._itemID = itemID;
                selection._listSlot.push_back( request );
                return true;
            }

            /** @brief 입혀 보기입니다. 펼쳐서 해석만 하고 아무것도 바꾸지 않습니다. */
            static void previewSelection( const AppearanceDatabase& database, const AppearanceSelection& selection, const ExpandedAppearance& current, ResolvedAppearance& outResolved, AppearanceSelectionReport& outReport )
            {
                ExpandedAppearance previewAppearance;
                AppearanceSelection::applySelection( database, selection, current, previewAppearance, outReport );
                ResolvedAppearance::resolve( database, previewAppearance, outResolved );
            }
        };
    } // namespace

    AppearanceEditModel::AppearanceEditModel( CommandStack& stack, InteractionDelegate readInteraction )
        : _selection{}
        , _state{ stack }
        , _revision{ 0 }
    {
        // 단계의 바이트는 선택의 반사 직렬화 크기다(`EditSnapshotBytes`). 공유 코드(`AppearanceSelection::encode`)는 콘텐츠 데이터베이스가 있어야 해서 이 모델이 쓸 수 없다.
        _state.bind( SW_DELEGATE_LAMBDA( Delegate<AppearanceSelection()>, [this]()
        { return _selection; } ),
                     SW_DELEGATE_LAMBDA( Delegate<bool( const AppearanceSelection& )>, [this]( const AppearanceSelection& snapshot )
        {
            _selection = snapshot;
            ++_revision;
            return true;
        } ),
                     std::move( readInteraction ) );
    }

    template <typename TMutate>
    bool AppearanceEditModel::commitEdit( string_view label, TMutate&& mutate )
    {
        if ( _state.getEditRecorder().edit( label, std::forward<TMutate>( mutate ) ) == false )
            return false;
        ++_revision;
        return true;
    }

    void AppearanceEditModel::setSelection( const AppearanceSelection& selection )
    {
        _selection = selection;
        _state.reset( selection );
        ++_revision;
    }

    bool AppearanceEditModel::setSlotItem( const hashed_string& slot, const hashed_string& itemID )
    {
        if ( slot.empty() )
            return false;
        const AppearanceSlotRequest* pExisting = AppearanceEditModelInternal::findSlot( _selection, slot );
        if ( pExisting != nullptr && pExisting->_itemID == itemID )
            return false;
        return commitEdit( "Set Slot Item", [this, &slot, &itemID]
        {
            AppearanceEditModelInternal::assignSlotItem( _selection, slot, itemID );
            return true;
        } );
    }

    bool AppearanceEditModel::removeSlot( const hashed_string& slot )
    {
        const optional<size_t> slotIndex = VectorUtil::findIndexBy<&AppearanceSlotRequest::_slot>( _selection._listSlot, slot );
        if ( slotIndex.has_value() == false )
            return false;
        return commitEdit( "Remove Slot", [this, index = *slotIndex]
        {
            VectorUtil::removeAt( _selection._listSlot, index );
            return true;
        } );
    }

    bool AppearanceEditModel::setSlotHidden( const hashed_string& slot, bool bHidden )
    {
        AppearanceSlotRequest* pExisting = AppearanceEditModelInternal::findSlot( _selection, slot );
        const uint8            flag      = bHidden ? SW_TRUE : SW_FALSE;
        if ( pExisting == nullptr || pExisting->_bHiddenByPlayer == flag )
            return false;
        return commitEdit( "Hide Slot", [pExisting, flag]
        {
            pExisting->_bHiddenByPlayer = flag;
            return true;
        } );
    }

    bool AppearanceEditModel::addSkinLayer( const hashed_string& layer, const SRGBColor& color, float32 opacity )
    {
        if ( layer.empty() )
            return false;
        return commitEdit( "Add Skin Layer", [this, &layer, &color, opacity]
        {
            SkinLayerValue value;
            value._layer   = layer;
            value._color   = color;
            value._opacity = opacity;
            _selection._listSkinLayer.push_back( value );
            return true;
        } );
    }

    bool AppearanceEditModel::removeSkinLayer( uint32 index )
    {
        if ( index >= _selection._listSkinLayer.size() )
            return false;
        return commitEdit( "Remove Skin Layer", [this, index]
        {
            VectorUtil::removeAt( _selection._listSkinLayer, index );
            return true;
        } );
    }

    bool AppearanceEditModel::moveSkinLayer( uint32 index, int32 delta )
    {
        const int64 target   = static_cast<int64>( index ) + delta;
        const bool  bInRange = index < _selection._listSkinLayer.size() && 0 <= target && target < static_cast<int64>( _selection._listSkinLayer.size() );
        if ( bInRange == false || delta == 0 )
            return false;
        return commitEdit( "Move Skin Layer", [this, index, target]
        {
            std::swap( _selection._listSkinLayer[index], _selection._listSkinLayer[static_cast<size_t>( target )] );
            return true;
        } );
    }

    bool AppearanceEditModel::setSkinLayer( uint32 index, const SkinLayerValue& value )
    {
        if ( index >= _selection._listSkinLayer.size() || _selection._listSkinLayer[index] == value )
            return false;
        return commitEdit( "Edit Skin Layer", [this, index, &value]
        {
            _selection._listSkinLayer[index] = value;
            return true;
        } );
    }

    bool AppearanceEditModel::setNumber( const hashed_string& parameter, float32 value )
    {
        const CustomizationValue* pCurrent = _selection._customization.findValue( parameter );
        if ( pCurrent != nullptr && pCurrent->_number._x == value )
            return false;
        return commitEdit( "Set Customization", [this, &parameter, value]
        {
            _selection._customization.setNumber( parameter, value );
            return true;
        } );
    }

    bool AppearanceEditModel::setColor( const hashed_string& parameter, const float4& color )
    {
        const CustomizationValue* pCurrent = _selection._customization.findValue( parameter );
        if ( pCurrent != nullptr && pCurrent->_number == color )
            return false;
        return commitEdit( "Set Customization Color", [this, &parameter, &color]
        {
            _selection._customization.setColor( parameter, color );
            return true;
        } );
    }

    bool AppearanceEditModel::isSymmetryPartner( const CustomizationParamDef& param, const CustomizationParamDef& other )
    {
        if ( param._symmetry.empty() || other._name == param._name )
            return false;
        return other._symmetry == param._symmetry && other._type == param._type;
    }

    void AppearanceEditModel::setNumberSymmetric( const vector<CustomizationParamDef>& listParameter, const CustomizationParamDef& param, float32 value )
    {
        (void)setNumber( param._name, value ); // 같은 값이면 false 이고 그대로 둔다
        for ( const CustomizationParamDef& other : listParameter )
        {
            if ( isSymmetryPartner( param, other ) )
                (void)setNumber( other._name, MathUtil::clamp( value, other._min, other._max ) );
        }
    }

    void AppearanceEditModel::setColorSymmetric( const vector<CustomizationParamDef>& listParameter, const CustomizationParamDef& param, const float4& color )
    {
        (void)setColor( param._name, color ); // 같은 값이면 false 이고 그대로 둔다
        for ( const CustomizationParamDef& other : listParameter )
        {
            if ( isSymmetryPartner( param, other ) )
                (void)setColor( other._name, color );
        }
    }

    bool AppearanceEditModel::setOption( const hashed_string& parameter, const hashed_string& option )
    {
        const CustomizationValue* pCurrent = _selection._customization.findValue( parameter );
        if ( pCurrent != nullptr && pCurrent->_option == option )
            return false;
        return commitEdit( "Set Customization Option", [this, &parameter, &option]
        {
            _selection._customization.setOption( parameter, option );
            return true;
        } );
    }

    bool AppearanceEditModel::setBodyType( const hashed_string& bodyType )
    {
        if ( _selection._bodyType == bodyType )
            return false;
        return commitEdit( "Set Body Type", [this, &bodyType]
        {
            _selection._bodyType = bodyType;
            return true;
        } );
    }

    bool AppearanceEditModel::setBodyShape( const hashed_string& bodyShape )
    {
        if ( _selection._bodyShape == bodyShape )
            return false;
        return commitEdit( "Set Body Shape", [this, &bodyShape]
        {
            _selection._bodyShape = bodyShape;
            return true;
        } );
    }

    bool AppearanceEditModel::setFace( const hashed_string& face )
    {
        if ( _selection._face == face )
            return false;
        return commitEdit( "Set Face", [this, &face]
        {
            _selection._face = face;
            return true;
        } );
    }

    bool AppearanceEditModel::setBasePreset( const hashed_string& basePresetID )
    {
        if ( _selection._basePresetID == basePresetID )
            return false;
        return commitEdit( "Set Base Preset", [this, &basePresetID]
        {
            _selection._basePresetID = basePresetID;
            return true;
        } );
    }

    hashed_string AppearanceEditModel::findSlotItem( const hashed_string& slot ) const
    {
        const AppearanceSlotRequest* pRequest = VectorUtil::findBy<&AppearanceSlotRequest::_slot>( _selection._listSlot, slot );
        return pRequest != nullptr ? pRequest->_itemID : hashed_string{};
    }

    expected<void> AppearanceEditModel::loadFromPreset( const UserAppearancePresetStore& store, string_view name, const AppearanceDatabase& database )
    {
        AppearanceSelection  selection;
        const expected<void> decoded = store.decodePreset( name, database, selection );
        if ( decoded.has_value() )
            setSelection( selection );
        return decoded;
    }

    void AppearanceEditModel::collectSlotItems( const AppearanceDatabase& database, const hashed_string& slot, vector<hashed_string>& outListItem )
    {
        outListItem.clear();
        hashed_string accepted = slot;
        for ( const AppearanceSlotDef& def : database.getSlotCatalog().getSlots() )
        {
            if ( def._name == slot && def._accept.empty() == false )
                accepted = def._accept;
        }
        for ( const ItemDef& item : database.requireItemCatalog().getAll() )
        {
            if ( item.isEquipment() && item._equipSlot == accepted )
                outListItem.push_back( item._id );
        }
    }

    bool AppearanceEditModel::equipSet( const AppearanceDatabase& database, const hashed_string& setID )
    {
        const EquipmentSetDef* pSet = database.getSets().findSet( setID );
        if ( pSet == nullptr )
            return false;
        vector<EquipmentSetPieceDef> listPiece;
        database.getSets().computePieces( *pSet, _selection._bodyType, listPiece );

        return commitEdit( "Equip Set", [this, &listPiece]
        {
            bool bChanged = false;
            for ( const EquipmentSetPieceDef& piece : listPiece )
            {
                if ( piece._listItem.empty() == false )
                    bChanged = AppearanceEditModelInternal::assignSlotItem( _selection, piece._slot, piece._listItem.front() ) || bChanged;
            }
            return bChanged;
        } );
    }

    void AppearanceEditModel::previewResolved( const AppearanceDatabase& database, ResolvedAppearance& outResolved, AppearanceSelectionReport& outReport ) const
    {
        AppearanceEditModelInternal::previewSelection( database, _selection, ExpandedAppearance{}, outResolved, outReport );
    }
} // namespace sw::editor
