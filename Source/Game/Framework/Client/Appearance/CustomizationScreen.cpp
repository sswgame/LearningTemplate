#include "pch.h"

#include "Game/Framework/Client/Appearance/CustomizationScreen.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Log/Logger.h"
#include "Core/Math/PackedValues.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Layout/BoxPanel.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/RotatorWidget.h"
#include "Engine/UI/Widget/SliderWidget.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Game/Framework/Client/Appearance/WardrobeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Save/SaveBlockList.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CustomizationSchemaDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct CustomizationScreenInternal
        {
            /** @brief 자유 색의 채널 줄 하나입니다. */
            struct ChannelRow
            {
                const utf8* _pSuffix;
                const utf8* _pLabel;
                float32 float4::* _pValue;
            };
            /** @brief 표시(피부 층)의 자리 — 줄이 고치는 값이고 `placeSkinLayer` 의 인자입니다. */
            struct MarkPlacement
            {
                float32 _u;
                float32 _v;
                float32 _size;
                float32 _degrees;
            };
            static MarkPlacement makeMarkPlacement( const SkinLayerValue& value ) { return MarkPlacement{ value._offset._x, value._offset._y, value._scale._x, value._rotation.degrees() }; }
            /** @brief 표시의 자리 줄 하나입니다. */
            struct MarkRow
            {
                const utf8* _pSuffix;
                const utf8* _pLabel;
                float32     _min;
                float32     _max;
                float32 MarkPlacement::* _pValue;
            };

            static constexpr const utf8* kParamKeyPrefix  = "Customization.Param.";
            static constexpr const utf8* kOptionKeyPrefix = "Customization.Option.";
            static constexpr ChannelRow  kArrChannelRow[] = {
                {".r", "R", &float4::_x},
                {".g", "G", &float4::_y},
                {".b", "B", &float4::_z},
            };
            static constexpr float32 kRowSpacing   = 12.0f;
            static constexpr float32 kLabelWidth   = 180.0f;
            static constexpr float32 kControlWidth = 220.0f;

            static constexpr const utf8* kMarkKeyPrefix = "Customization.Mark.";
            static constexpr const utf8* kMarkRowPrefix = "Mark.";
            static constexpr MarkRow     kArrMarkRow[]  = {
                {    ".u",     "Customization.MarkField.U",    0.0f,   1.0f,       &MarkPlacement::_u},
                {    ".v",     "Customization.MarkField.V",    0.0f,   1.0f,       &MarkPlacement::_v},
                { ".size",  "Customization.MarkField.Size",   0.05f,   0.5f,    &MarkPlacement::_size},
                {".angle", "Customization.MarkField.Angle", -180.0f, 180.0f, &MarkPlacement::_degrees},
            };
            static constexpr float32 kDefaultMarkSize = 0.15f;

            /** @brief @p appearance 의 지금 선택에 든 층 @p layer 를 @p outValue 에 담습니다. 없으면 false 입니다. */
            [[nodiscard]] static bool tryGetMark( const CharacterAppearanceComponent& appearance, const hashed_string& layer, SkinLayerValue& outValue )
            {
                AppearanceSelection selection;
                appearance.captureSelection( selection );
                const SkinLayerValue* const pValue = VectorUtil::findBy<&SkinLayerValue::_layer>( selection._listSkinLayer, layer );
                if ( pValue == nullptr )
                    return false;
                outValue = *pValue;
                return true;
            }

            static string makeKey( const utf8* pPrefix, const hashed_string& name )
            {
                StringBuilder<constant::buffer::kMax128> key;
                key.appendFormat( "%#%#", pPrefix, name.c_str() );
                return key.toString();
            }

            static void setSlotWidth( Widget& widget, float32 width )
            {
                WidgetLayoutSlot slot   = widget.getLayoutSlot();
                slot._widthOverride     = width;
                slot._verticalAlignment = UIAlignment::Center;
                widget.setLayoutSlot( slot );
            }
        };
    } // namespace

    CustomizationScreen::CustomizationScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
        , _listRow{}
        , _listSubscription{}
        , _wardrobe{}
        , _baseline{}
        , _user{}
        , _saveBlock{}
        , _bEdited{ SW_FALSE }
    {
    }

    CustomizationScreen::~CustomizationScreen() = default;

    UIScreenHandle CustomizationScreen::open( UISubsystem& ui, string_view documentPath, WardrobeComponent& wardrobe, GameObjectHandle user )
    {
        // 줄은 올리기 전에 짓는다 — 탐색 방식으로 열면 올리는 순간 첫 줄에 포커스가 서야 한다.
        return ui.openScreen<CustomizationScreen>( documentPath, [&wardrobe, user]( CustomizationScreen& screen )
        { return screen.bind( wardrobe, user ); } );
    }

    bool CustomizationScreen::bind( WardrobeComponent& wardrobe, GameObjectHandle user )
    {
        endPreview(); // 다시 겨누면 앞 미리보기가 기준(`_baseline`)에 섞이지 않게
        _wardrobe = WeakRef<WardrobeComponent>{ wardrobe };
        _user     = user;
        _listSubscription.clear();
        _listRow.clear();

        CharacterAppearanceComponent* const pAppearance = findAppearance();
        if ( pAppearance == nullptr )
        {
            SW_LOG_ERROR_ID( "CustomizationScreen.NoAppearance", "Customization screen %# needs a user with a CharacterAppearanceComponent", getDocumentPath().c_str() );
            return false;
        }
        pAppearance->captureSelection( _baseline );
        const CustomizationSchemaDef* const pSchema = findSchema( *pAppearance );
        if ( _baseline._basePresetID.empty() || pSchema == nullptr )
        {
            SW_LOG_WARNING_ID( "CustomizationScreen.NotCustomizable", "'%#' is not dressed yet or wears no customization schema - the screen was not opened", pAppearance->getOwnerName().c_str() );
            return false;
        }
        PanelWidget* const pRows = getTree().findWidget<PanelWidget>( hashed_string( kRowsName ) );
        if ( pRows == nullptr )
        {
            SW_LOG_ERROR_ID( "CustomizationScreen.DocumentNeedsRows", "Customization document %# needs a '%#' panel", getDocumentPath().c_str(), kRowsName );
            return false;
        }
        pRows->clearChildren();
        const CustomizationValueSet values = readValues( *pAppearance, *pSchema );
        for ( const CustomizationParamDef& param : pSchema->_listParameter )
        {
            addRows( *pRows, param, values );
        }
        addMarkRows( *pRows, *pAppearance );
        refreshEnabled();
        _saveBlock = GameInstanceSubsystem::getSubsystem<SaveBlockList>().block( hashed_string( "customization" ) );
        return true;
    }

    void CustomizationScreen::addRows( PanelWidget& panel, const CustomizationParamDef& param, const CustomizationValueSet& values )
    {
        using Internal                             = CustomizationScreenInternal;
        const CustomizationValue* const pValue     = values.findValue( param._name );
        const CustomizationValue        value      = pValue != nullptr ? *pValue : param.makeDefaultValue();
        const string                    label      = Internal::makeKey( Internal::kParamKeyPrefix, param._name );
        const bool                      bSwatch    = param._type == CustomizationType::Color && param._listSwatch.empty() == false;
        const bool                      bFreeColor = param._type == CustomizationType::Color && bSwatch == false;
        const size_t                    rowIndex   = _listRow.size();

        if ( CustomizationParamDef::isOptionType( param._type ) || bSwatch )
        {
            vector<string> listChoice;
            uint32         selected = constant::InvalidIndex::kUint32;
            if ( bSwatch )
            {
                for ( uint32 index = 0; index < param._listSwatch.size(); ++index )
                {
                    listChoice.push_back( SW_LOCALIZED_MESSAGE( "Customization", "Swatch" ).addInteger( "index", index + 1 ).addInteger( "count", static_cast<int64>( param._listSwatch.size() ) ).str() );
                    if ( unorm8x4::fromFloat4( param._listSwatch[index] ).toFloat4() == value._number )
                        selected = index;
                }
            }
            else
            {
                for ( uint32 index = 0; index < param._listChoice.size(); ++index )
                {
                    listChoice.push_back( Internal::makeKey( Internal::kOptionKeyPrefix, param._listChoice[index]._name ) );
                    if ( param._listChoice[index]._name == value._option )
                        selected = index;
                }
            }
            unique_ptr<RotatorWidget> rotator = make_unique<RotatorWidget>();
            rotator->setChoices( listChoice );
            rotator->setSelectedIndex( selected );
            _listSubscription.push_back( rotator->getOnSelectionChanged().add( SW_DELEGATE_LAMBDA( Delegate<void( uint32 )>, [this, rowIndex]( uint32 index )
            { onChoiceChanged( rowIndex, index ); } ) ) );
            addRow( panel, label, string( param._name.c_str() ), std::move( rotator ), Row{ nullptr, param._name, kNoChannel } );
            return;
        }

        const int32 channelCount = bFreeColor ? static_cast<int32>( SW_COUNT_OF( Internal::kArrChannelRow ) ) : 1;
        for ( int32 channel = 0; channel < channelCount; ++channel )
        {
            const float32            minValue = bFreeColor ? 0.0f : param._min;
            const float32            maxValue = bFreeColor ? 1.0f : param._max;
            float4                   number   = value._number;
            unique_ptr<SliderWidget> slider   = make_unique<SliderWidget>();
            slider->setRange( minValue, maxValue, ( maxValue - minValue ) * kSliderStepFraction );
            slider->setValue( bFreeColor ? number.*Internal::kArrChannelRow[channel]._pValue : number._x );
            const size_t sliderRow = _listRow.size();
            _listSubscription.push_back( slider->getOnValueChanged().add( SW_DELEGATE_LAMBDA( Delegate<void( float32 )>, [this, sliderRow]( float32 newValue )
            { onSliderChanged( sliderRow, newValue ); } ) ) );
            StringBuilder<constant::buffer::kMax128> name;
            name.appendFormat( "%#%#", param._name.c_str(), bFreeColor ? Internal::kArrChannelRow[channel]._pSuffix : "" );
            const string rowLabel = bFreeColor ? SW_LOCALIZED_MESSAGE( "Customization", "Channel" ).addKey( "name", label ).addText( "channel", Internal::kArrChannelRow[channel]._pLabel ).str() : label;
            addRow( panel, rowLabel, name.toString(), std::move( slider ), Row{ nullptr, param._name, bFreeColor ? channel : kNoChannel } );
        }
    }

    void CustomizationScreen::addMarkRows( PanelWidget& panel, const CharacterAppearanceComponent& appearance )
    {
        using Internal                            = CustomizationScreenInternal;
        const AppearanceDatabase* const pDatabase = appearance.findDatabase();
        if ( pDatabase == nullptr )
            return;
        for ( const SkinLayerDef& layer : pDatabase->getSkinLayers().getLayers() )
        {
            if ( layer._bPlaceable == SW_FALSE )
                continue;
            SkinLayerValue value;
            const bool     bPlaced = Internal::tryGetMark( appearance, layer._id, value );
            const string   rowName = Internal::makeKey( Internal::kMarkRowPrefix, layer._id );

            unique_ptr<RotatorWidget> rotator = make_unique<RotatorWidget>();
            rotator->setChoices( { Internal::makeKey( Internal::kOptionKeyPrefix, hashed_string( "Off" ) ), Internal::makeKey( Internal::kOptionKeyPrefix, hashed_string( "On" ) ) } );
            rotator->setSelectedIndex( bPlaced ? 1u : 0u );
            const size_t toggleRow = _listRow.size();
            _listSubscription.push_back( rotator->getOnSelectionChanged().add( SW_DELEGATE_LAMBDA( Delegate<void( uint32 )>, [this, toggleRow]( uint32 selected )
            { onMarkToggled( toggleRow, selected ); } ) ) );
            addRow( panel, Internal::makeKey( Internal::kMarkKeyPrefix, layer._id ), rowName, std::move( rotator ), Row{ nullptr, layer._id, kNoChannel, SW_TRUE } );

            const Internal::MarkPlacement placement = Internal::makeMarkPlacement( value );
            for ( int32 field = 0; field < static_cast<int32>( SW_COUNT_OF( Internal::kArrMarkRow ) ); ++field )
            {
                const Internal::MarkRow& markRow  = Internal::kArrMarkRow[field];
                const float32            minValue = markRow._min;
                const float32            maxValue = markRow._max;
                unique_ptr<SliderWidget> slider   = make_unique<SliderWidget>();
                slider->setRange( minValue, maxValue, ( maxValue - minValue ) * kSliderStepFraction );
                slider->setValue( placement.*markRow._pValue );
                const size_t sliderRow = _listRow.size();
                _listSubscription.push_back( slider->getOnValueChanged().add( SW_DELEGATE_LAMBDA( Delegate<void( float32 )>, [this, sliderRow]( float32 newValue )
                { onMarkSliderChanged( sliderRow, newValue ); } ) ) );
                StringBuilder<constant::buffer::kMax128> name;
                name.appendFormat( "%#%#", rowName.c_str(), markRow._pSuffix );
                addRow( panel, string( markRow._pLabel ), name.toString(), std::move( slider ), Row{ nullptr, layer._id, field, SW_TRUE } );
            }
        }
    }

    void CustomizationScreen::addRow( PanelWidget& panel, const string& labelText, const string& widgetName, unique_ptr<Widget> control, const Row& row )
    {
        using Internal               = CustomizationScreenInternal;
        unique_ptr<BoxPanel>   line  = make_unique<BoxPanel>();
        unique_ptr<TextWidget> label = make_unique<TextWidget>();
        line->setSpacing( Internal::kRowSpacing );
        label->setText( labelText );
        control->setName( hashed_string( widgetName ) );
        Internal::setSlotWidth( *label, Internal::kLabelWidth );
        Internal::setSlotWidth( *control, Internal::kControlWidth );
        _listRow.push_back( Row{ control.get(), row._parameter, row._channel, row._bMark } );
        (void)line->addChild( std::move( label ) );
        (void)line->addChild( std::move( control ) );
        (void)panel.addChild( std::move( line ) );
    }

    void CustomizationScreen::onChoiceChanged( size_t rowIndex, uint32 selected )
    {
        CharacterAppearanceComponent* const pAppearance = findAppearance();
        const CustomizationSchemaDef* const pSchema     = pAppearance != nullptr ? findSchema( *pAppearance ) : nullptr;
        const CustomizationParamDef* const  pParam      = pSchema != nullptr ? pSchema->findParameter( _listRow[rowIndex]._parameter ) : nullptr;
        if ( pParam == nullptr )
            return;
        const bool bOption  = CustomizationParamDef::isOptionType( pParam->_type );
        const bool bInRange = selected < ( bOption ? pParam->_listChoice.size() : pParam->_listSwatch.size() );
        if ( bInRange == false )
            return;
        const bool bApplied = bOption ? pAppearance->applyOptionValue( pParam->_name, pParam->_listChoice[selected]._name ) : pAppearance->applyColorValue( pParam->_name, pParam->_listSwatch[selected] );
        if ( bApplied )
            _bEdited = SW_TRUE;
        if ( bApplied && bOption )
            (void)GameSound::postEvent( pParam->_listChoice[selected]._voiceSound ); // 목소리 미리 듣기(빈 이름은 소리 없음)
        refreshEnabled();
    }

    void CustomizationScreen::onSliderChanged( size_t rowIndex, float32 value )
    {
        const Row&                          row         = _listRow[rowIndex];
        CharacterAppearanceComponent* const pAppearance = findAppearance();
        const CustomizationSchemaDef* const pSchema     = pAppearance != nullptr ? findSchema( *pAppearance ) : nullptr;
        if ( pSchema == nullptr )
            return;
        bool bApplied = false;
        if ( row._channel == kNoChannel )
        {
            bApplied = pAppearance->applySliderValue( row._parameter, value );
        }
        else
        {
            // 색은 한 값이다 — 지금 색에서 이 채널만 바꿔 건다.
            const CustomizationValueSet     values = readValues( *pAppearance, *pSchema );
            const CustomizationValue* const pColor = values.findValue( row._parameter );
            if ( pColor == nullptr )
                return;
            float4 color                                                             = pColor->_number;
            color.*CustomizationScreenInternal::kArrChannelRow[row._channel]._pValue = value;
            bApplied                                                                 = pAppearance->applyColorValue( row._parameter, color );
        }
        if ( bApplied )
            _bEdited = SW_TRUE;
        refreshEnabled();
    }

    void CustomizationScreen::onMarkToggled( size_t rowIndex, uint32 selected )
    {
        using Internal                                  = CustomizationScreenInternal;
        CharacterAppearanceComponent* const pAppearance = findAppearance();
        const AppearanceDatabase* const     pDatabase   = pAppearance != nullptr ? pAppearance->findDatabase() : nullptr;
        const hashed_string                 layerID     = _listRow[rowIndex]._parameter;
        const SkinLayerDef* const           pLayer      = pDatabase != nullptr ? pDatabase->getSkinLayers().findLayer( layerID ) : nullptr;
        if ( pLayer == nullptr )
            return;
        const float2 center   = float2{ ( pLayer->_regionMin._x + pLayer->_regionMax._x ) * 0.5f, ( pLayer->_regionMin._y + pLayer->_regionMax._y ) * 0.5f };
        const bool   bApplied = selected == 1u ? pAppearance->placeSkinLayer( layerID, center._x, center._y, Internal::kDefaultMarkSize, 0.0f ) : pAppearance->removeSkinLayer( layerID );
        if ( bApplied )
            _bEdited = SW_TRUE;
        refreshEnabled();
    }

    void CustomizationScreen::onMarkSliderChanged( size_t rowIndex, float32 value )
    {
        const Row&                          row         = _listRow[rowIndex];
        CharacterAppearanceComponent* const pAppearance = findAppearance();
        SkinLayerValue                      current;
        if ( pAppearance == nullptr || CustomizationScreenInternal::tryGetMark( *pAppearance, row._parameter, current ) == false )
            return;
        CustomizationScreenInternal::MarkPlacement placement                      = CustomizationScreenInternal::makeMarkPlacement( current );
        placement.*CustomizationScreenInternal::kArrMarkRow[row._channel]._pValue = value;
        if ( pAppearance->placeSkinLayer( row._parameter, placement._u, placement._v, placement._size, placement._degrees ) )
            _bEdited = SW_TRUE;
    }

    void CustomizationScreen::apply()
    {
        _bEdited = SW_FALSE; // 고른 값을 남긴다
        close();
    }

    void CustomizationScreen::cancel()
    {
        (void)onBack();
    }

    void CustomizationScreen::onClosing()
    {
        endPreview();
    }

    void CustomizationScreen::endPreview()
    {
        CharacterAppearanceComponent* const pAppearance = findAppearance();
        if ( _bEdited == SW_TRUE && pAppearance != nullptr )
            pAppearance->applySelection( _baseline );
        _bEdited = SW_FALSE;
        _saveBlock.reset();
    }

    CharacterAppearanceComponent* CustomizationScreen::findAppearance() const
    {
        const WardrobeComponent* const pWardrobe = _wardrobe.get();
        return pWardrobe != nullptr ? pWardrobe->findAppearance( _user ) : nullptr;
    }

    const CustomizationSchemaDef* CustomizationScreen::findSchema( const CharacterAppearanceComponent& appearance ) const
    {
        const AppearanceDatabase* const pDatabase = appearance.findDatabase();
        return pDatabase != nullptr ? pDatabase->getSchemas().findSchema( _baseline._schema ) : nullptr;
    }

    CustomizationValueSet CustomizationScreen::readValues( const CharacterAppearanceComponent& appearance, const CustomizationSchemaDef& schema ) const
    {
        AppearanceSelection selection;
        appearance.captureSelection( selection );
        CustomizationValueSet values;
        const expected<void>  normalized = schema.normalize( selection._customization, values, nullptr );
        if ( normalized.has_value() == false )
            SW_LOG_WARNING_ID( "CustomizationScreen.ValuesNewerThanSchema", "Customization values of '%#' are newer than the schema - the screen shows defaults", appearance.getOwnerName().c_str() );
        return values;
    }

    void CustomizationScreen::refreshEnabled()
    {
        const CharacterAppearanceComponent* const pAppearance = findAppearance();
        const CustomizationSchemaDef* const       pSchema     = pAppearance != nullptr ? findSchema( *pAppearance ) : nullptr;
        if ( pSchema == nullptr )
            return;
        const CustomizationValueSet values = readValues( *pAppearance, *pSchema );
        for ( const Row& row : _listRow )
        {
            if ( row._bMark == SW_TRUE )
            {
                SkinLayerValue value;
                if ( row._channel != kNoChannel )
                    row._pControl->setEnabled( CustomizationScreenInternal::tryGetMark( *pAppearance, row._parameter, value ) );
                continue;
            }
            const CustomizationParamDef* const pParam = pSchema->findParameter( row._parameter );
            if ( pParam != nullptr )
                row._pControl->setEnabled( pParam->isActive( *pSchema, values ) );
        }
    }
} // namespace sw
