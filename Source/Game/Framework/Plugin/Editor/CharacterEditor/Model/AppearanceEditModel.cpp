#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/AppearanceEditModel.h"

#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CustomizationSchemaDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/ResolvedAppearance.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/UserAppearancePresetStore.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"

namespace sw::editor
{
    namespace
    {
        struct AppearanceEditModelInternal
        {
            static bool isSameSlot( const AppearanceSlotRequest& lhs, const AppearanceSlotRequest& rhs )
            {
                const bool bSameName = lhs._slot == rhs._slot && lhs._itemID == rhs._itemID && lhs._visibleVisual == rhs._visibleVisual && lhs._state == rhs._state;
                if ( bSameName == false )
                    return false;
                const bool bSameState = lhs._damage == rhs._damage && lhs._bSuppressed == rhs._bSuppressed && lhs._bHiddenByPlayer == rhs._bHiddenByPlayer;
                if ( bSameState == false || lhs._customization.isEquivalent( rhs._customization ) == false )
                    return false;
                return isSameNameList( lhs._listDetachedPart, rhs._listDetachedPart );
            }

            static bool isSameNameList( const vector<hashed_string>& listLeft, const vector<hashed_string>& listRight )
            {
                if ( listLeft.size() != listRight.size() )
                    return false;
                for ( size_t index = 0; index < listLeft.size(); ++index )
                {
                    if ( ( listLeft[index] == listRight[index] ) == false )
                        return false;
                }
                return true;
            }

            static bool isSameSelection( const AppearanceSelection& lhs, const AppearanceSelection& rhs )
            {
                const bool bSameHeader = lhs._basePresetID == rhs._basePresetID && lhs._schema == rhs._schema && lhs._bodyType == rhs._bodyType &&
                                         lhs._bodyShape == rhs._bodyShape && lhs._face == rhs._face && lhs._seed == rhs._seed;
                const bool bSameBody  = bSameHeader && lhs._customization.isEquivalent( rhs._customization );
                const bool bSameLists = isSameNameList( lhs._listCategory, rhs._listCategory ) && lhs._listSlot.size() == rhs._listSlot.size() && lhs._listSkinLayer == rhs._listSkinLayer;
                if ( bSameBody == false || bSameLists == false )
                    return false;
                for ( size_t index = 0; index < lhs._listSlot.size(); ++index )
                {
                    if ( isSameSlot( lhs._listSlot[index], rhs._listSlot[index] ) == false )
                        return false;
                }
                return true;
            }

            /**
             * @brief 되돌리기 단계 하나가 쥔 바이트입니다(`EditSnapshotHistory::bindMeasured`). 칸 크기에 꾸미기 값 · 떨어진 부품 같은 중첩 목록까지 더한다.
             * @details 선택의 직렬화(`AppearanceSelection::encode`)는 콘텐츠 데이터베이스가 있어야 하는데 이 모델은 데이터베이스를 모른다. 그래서 칸으로 센다.
             */
            static uint64 measureSnapshot( const AppearanceSelection& selection )
            {
                size_t bytes = sizeof( AppearanceSelection ) + selection._customization.getCount() * sizeof( CustomizationValue ) +
                               selection._listSkinLayer.size() * sizeof( SkinLayerValue ) + selection._listCategory.size() * sizeof( hashed_string );
                for ( const AppearanceSlotRequest& request : selection._listSlot )
                {
                    bytes += sizeof( AppearanceSlotRequest ) + request._customization.getCount() * sizeof( CustomizationValue ) + request._listDetachedPart.size() * sizeof( hashed_string );
                }
                return static_cast<uint64>( bytes );
            }

            static AppearanceSlotRequest* findSlot( AppearanceSelection& selection, const hashed_string& slot )
            {
                for ( AppearanceSlotRequest& request : selection._listSlot )
                {
                    if ( request._slot == slot )
                        return &request;
                }
                return nullptr;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    AppearanceEditModel::AppearanceEditModel( CommandStack& stack, InteractionDelegate readInteraction )
        : _selection{}
        , _state{ stack }
        , _revision{ 0 }
    {
        _state.bindMeasured( SW_DELEGATE_LAMBDA( CaptureDelegate, [this]()
        { return _selection; } ),
                             SW_DELEGATE_LAMBDA( ApplyDelegate, [this]( const AppearanceSelection& snapshot )
        {
            _selection = snapshot;
            ++_revision;
            return true;
        } ),
                             SW_DELEGATE_LAMBDA( MeasureDelegate, []( const AppearanceSelection& snapshot )
        { return AppearanceEditModelInternal::measureSnapshot( snapshot ); } ),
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
        AppearanceSlotRequest* pExisting = AppearanceEditModelInternal::findSlot( _selection, slot );
        if ( pExisting != nullptr && pExisting->_itemID == itemID )
            return false;
        return commitEdit( "Set Slot Item", [this, pExisting, &slot, &itemID]()
        {
            if ( pExisting != nullptr )
            {
                pExisting->_itemID = itemID;
                return true;
            }
            AppearanceSlotRequest request;
            request._slot   = slot;
            request._itemID = itemID;
            _selection._listSlot.push_back( request );
            return true;
        } );
    }

    bool AppearanceEditModel::removeSlot( const hashed_string& slot )
    {
        for ( size_t index = 0; index < _selection._listSlot.size(); ++index )
        {
            if ( _selection._listSlot[index]._slot == slot )
            {
                return commitEdit( "Remove Slot", [this, index]()
                {
                    _selection._listSlot.erase( _selection._listSlot.begin() + static_cast<ptrdiff_t>( index ) );
                    return true;
                } );
            }
        }
        return false;
    }

    bool AppearanceEditModel::setSlotHidden( const hashed_string& slot, bool bHidden )
    {
        AppearanceSlotRequest* pExisting = AppearanceEditModelInternal::findSlot( _selection, slot );
        const uint8            flag      = bHidden ? SW_TRUE : SW_FALSE;
        if ( pExisting == nullptr || pExisting->_bHiddenByPlayer == flag )
            return false;
        return commitEdit( "Hide Slot", [pExisting, flag]()
        {
            pExisting->_bHiddenByPlayer = flag;
            return true;
        } );
    }

    bool AppearanceEditModel::addSkinLayer( const hashed_string& layer, const SRGBColor& color, float32 opacity )
    {
        if ( layer.empty() )
            return false;
        return commitEdit( "Add Skin Layer", [this, &layer, &color, opacity]()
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
        return commitEdit( "Remove Skin Layer", [this, index]()
        {
            _selection._listSkinLayer.erase( _selection._listSkinLayer.begin() + static_cast<ptrdiff_t>( index ) );
            return true;
        } );
    }

    bool AppearanceEditModel::moveSkinLayer( uint32 index, int32 delta )
    {
        const int64 target   = static_cast<int64>( index ) + delta;
        const bool  bInRange = index < _selection._listSkinLayer.size() && 0 <= target && target < static_cast<int64>( _selection._listSkinLayer.size() );
        if ( bInRange == false || delta == 0 )
            return false;
        return commitEdit( "Move Skin Layer", [this, index, target]()
        {
            std::swap( _selection._listSkinLayer[index], _selection._listSkinLayer[static_cast<size_t>( target )] );
            return true;
        } );
    }

    bool AppearanceEditModel::setSkinLayer( uint32 index, const SkinLayerValue& value )
    {
        if ( index >= _selection._listSkinLayer.size() || _selection._listSkinLayer[index] == value )
            return false;
        return commitEdit( "Edit Skin Layer", [this, index, &value]()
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
        return commitEdit( "Set Customization", [this, &parameter, value]()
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
        return commitEdit( "Set Customization Color", [this, &parameter, &color]()
        {
            _selection._customization.setColor( parameter, color );
            return true;
        } );
    }

    bool AppearanceEditModel::isSymmetryPartner( const CustomizationParamDef& param, const CustomizationParamDef& other )
    {
        if ( param._symmetry.empty() || other._name == param._name )
            return false;
        return other._symmetry == param._symmetry && other._kind == param._kind;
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
        return commitEdit( "Set Customization Option", [this, &parameter, &option]()
        {
            _selection._customization.setOption( parameter, option );
            return true;
        } );
    }

    bool AppearanceEditModel::removeValue( const hashed_string& parameter )
    {
        if ( _selection._customization.findValue( parameter ) == nullptr )
            return false;
        return commitEdit( "Remove Customization", [this, &parameter]()
        { return _selection._customization.removeValue( parameter ); } );
    }

    bool AppearanceEditModel::setBodyType( const hashed_string& bodyType )
    {
        if ( _selection._bodyType == bodyType )
            return false;
        return commitEdit( "Set Body Type", [this, &bodyType]()
        {
            _selection._bodyType = bodyType;
            return true;
        } );
    }

    bool AppearanceEditModel::setBodyShape( const hashed_string& bodyShape )
    {
        if ( _selection._bodyShape == bodyShape )
            return false;
        return commitEdit( "Set Body Shape", [this, &bodyShape]()
        {
            _selection._bodyShape = bodyShape;
            return true;
        } );
    }

    bool AppearanceEditModel::setFace( const hashed_string& face )
    {
        if ( _selection._face == face )
            return false;
        return commitEdit( "Set Face", [this, &face]()
        {
            _selection._face = face;
            return true;
        } );
    }

    bool AppearanceEditModel::setBasePreset( const hashed_string& basePresetID )
    {
        if ( _selection._basePresetID == basePresetID )
            return false;
        return commitEdit( "Set Base Preset", [this, &basePresetID]()
        {
            _selection._basePresetID = basePresetID;
            return true;
        } );
    }

    bool AppearanceEditModel::setSeed( uint32 seed )
    {
        if ( _selection._seed == seed )
            return false;
        return commitEdit( "Set Seed", [this, seed]()
        {
            _selection._seed = seed;
            return true;
        } );
    }

    hashed_string AppearanceEditModel::findSlotItem( const hashed_string& slot ) const
    {
        for ( const AppearanceSlotRequest& request : _selection._listSlot )
        {
            if ( request._slot == slot )
                return request._itemID;
        }
        return hashed_string{};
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
        const ItemCatalog* pCatalog = database.getItemCatalog();
        if ( pCatalog == nullptr )
            return;
        hashed_string accepted = slot;
        for ( const AppearanceSlotDef& def : database.getSlotCatalog().getSlots() )
        {
            if ( def._name == slot && def._accept.empty() == false )
                accepted = def._accept;
        }
        for ( const ItemDef& item : pCatalog->getAll() )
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

        return commitEdit( "Equip Set", [this, &listPiece]()
        {
            const AppearanceSelection before = _selection;
            for ( const EquipmentSetPieceDef& piece : listPiece )
            {
                if ( piece._listItem.empty() )
                    continue;
                AppearanceSlotRequest* pExisting = AppearanceEditModelInternal::findSlot( _selection, piece._slot );
                if ( pExisting != nullptr )
                {
                    pExisting->_itemID = piece._listItem.front();
                }
                else
                {
                    AppearanceSlotRequest request;
                    request._slot   = piece._slot;
                    request._itemID = piece._listItem.front();
                    _selection._listSlot.push_back( request );
                }
            }
            return AppearanceEditModelInternal::isSameSelection( before, _selection ) == false;
        } );
    }

    void AppearanceEditModel::previewResolved( const AppearanceDatabase& database, ResolvedAppearance& outResolved, AppearanceSelectionReport& outReport ) const
    {
        AppearanceSelection::previewSelection( database, _selection, CharacterAppearanceSpec{}, nullptr, outResolved, outReport );
    }
} // namespace sw::editor
