#include "pch.h"

#include "Game/Framework/Client/Appearance/CustomizationScreen.h"

#include "Core/Base/Constants.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Log/Logger.h"
#include "Core/Math/PackedValues.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Layout/BoxPanel.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UI/Widgets/RotatorWidget.h"
#include "Engine/UI/Widgets/SliderWidget.h"
#include "Engine/UI/Widgets/TextWidget.h"

#include "Game/Framework/Client/Appearance/WardrobeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Save/SaveLock.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CustomizationSchemaDef.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct CustomizationScreenInternal
        {
            static constexpr const utf8* kParamKeyPrefix     = "Customization.Param.";
            static constexpr const utf8* kOptionKeyPrefix    = "Customization.Option.";
            static constexpr const utf8* kArrChannelSuffix[] = { ".r", ".g", ".b" };
            static constexpr const utf8* kArrChannelLabel[]  = { "R", "G", "B" };
            static constexpr float32     kRowSpacing         = 12.0f;
            static constexpr float32     kLabelWidth         = 180.0f;
            static constexpr float32     kControlWidth       = 220.0f;

            static string makeKey( const utf8* pPrefix, const hashed_string& name )
            {
                StringBuilder<constant::buffer::kMax128> key;
                key.appendFormat( "%#%#", pPrefix, name.c_str() );
                return string( key.view() );
            }

            static float32* findChannel( float4& color, int32 channel )
            {
                float32* const arrChannel[] = { &color._x, &color._y, &color._z };
                return arrChannel[channel];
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
        refreshEnabled();
        _saveBlock = game::getSubsystem<SaveLock>().block( hashed_string( "customization" ) );
        return true;
    }

    void CustomizationScreen::addRows( PanelWidget& panel, const CustomizationParamDef& param, const CustomizationValueSet& values )
    {
        using Internal                             = CustomizationScreenInternal;
        const CustomizationValue* const pValue     = values.findValue( param._name );
        const CustomizationValue        value      = pValue != nullptr ? *pValue : param.makeDefaultValue();
        const string                    label      = Internal::makeKey( Internal::kParamKeyPrefix, param._name );
        const bool                      bSwatch    = param._kind == CustomizationKind::Color && param._listSwatch.empty() == false;
        const bool                      bFreeColor = param._kind == CustomizationKind::Color && bSwatch == false;
        const size_t                    rowIndex   = _listRow.size();

        if ( CustomizationParamDef::isOptionKind( param._kind ) || bSwatch )
        {
            vector<string> listChoice;
            uint32         selected = constant::invalid_index::kUint32;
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
                for ( uint32 index = 0; index < param._listOption.size(); ++index )
                {
                    listChoice.push_back( Internal::makeKey( Internal::kOptionKeyPrefix, param._listOption[index]._name ) );
                    if ( param._listOption[index]._name == value._option )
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

        const int32 channelCount = bFreeColor ? static_cast<int32>( SW_COUNT_OF( Internal::kArrChannelSuffix ) ) : 1;
        for ( int32 channel = 0; channel < channelCount; ++channel )
        {
            const float32            minValue = bFreeColor ? 0.0f : param._min;
            const float32            maxValue = bFreeColor ? 1.0f : param._max;
            float4                   number   = value._number;
            unique_ptr<SliderWidget> slider   = make_unique<SliderWidget>();
            slider->setRange( minValue, maxValue, ( maxValue - minValue ) * kSliderStepFraction );
            slider->setValue( bFreeColor ? *Internal::findChannel( number, channel ) : number._x );
            const size_t sliderRow = _listRow.size();
            _listSubscription.push_back( slider->getOnValueChanged().add( SW_DELEGATE_LAMBDA( Delegate<void( float32 )>, [this, sliderRow]( float32 newValue )
            { onSliderChanged( sliderRow, newValue ); } ) ) );
            StringBuilder<constant::buffer::kMax128> name;
            name.appendFormat( "%#%#", param._name.c_str(), bFreeColor ? Internal::kArrChannelSuffix[channel] : "" );
            const string rowLabel = bFreeColor ? SW_LOCALIZED_MESSAGE( "Customization", "Channel" ).addKey( "name", label ).addText( "channel", Internal::kArrChannelLabel[channel] ).str() : label;
            addRow( panel, rowLabel, string( name.view() ), std::move( slider ), Row{ nullptr, param._name, bFreeColor ? channel : kNoChannel } );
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
        _listRow.push_back( Row{ control.get(), row._parameter, row._channel } );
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
        const bool bOption  = CustomizationParamDef::isOptionKind( pParam->_kind );
        const bool bInRange = selected < ( bOption ? pParam->_listOption.size() : pParam->_listSwatch.size() );
        if ( bInRange == false )
            return;
        const bool bApplied = bOption ? pAppearance->applyOptionValue( pParam->_name, pParam->_listOption[selected]._name ) : pAppearance->applyColorValue( pParam->_name, pParam->_listSwatch[selected] );
        if ( bApplied )
            _bEdited = SW_TRUE;
        if ( bApplied && bOption )
            (void)GameSound::postEvent( pParam->_listOption[selected]._voiceSound ); // 목소리 미리 듣기(빈 이름은 소리 없음)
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
            float4 color                                                     = pColor->_number;
            *CustomizationScreenInternal::findChannel( color, row._channel ) = value;
            bApplied                                                         = pAppearance->applyColorValue( row._parameter, color );
        }
        if ( bApplied )
            _bEdited = SW_TRUE;
        refreshEnabled();
    }

    bool CustomizationScreen::onCommand( const hashed_string& command, Widget& source )
    {
        const optional<CustomizationScreenCommand> parsed = tryParseEnum<CustomizationScreenCommand>( command.view() );
        if ( parsed.has_value() == false )
            return UIScreen::onCommand( command, source );
        switch ( *parsed )
        {
            case CustomizationScreenCommand::Apply:
            {
                _bEdited = SW_FALSE; // 고른 값을 남긴다
                close();
                break;
            }
            case CustomizationScreenCommand::Cancel:
            {
                return onBack();
            }
        }
        return true;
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
            const CustomizationParamDef* const pParam = pSchema->findParameter( row._parameter );
            if ( pParam != nullptr )
                row._pControl->setEnabled( pParam->isActive( *pSchema, values ) );
        }
    }
} // namespace sw
