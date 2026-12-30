#include "pch.h"

#include "Engine/UI/Style/UIWidgetSkin.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Cache/BuiltInAssetCacheRegistration.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/UI/Style/UIStyleSheetAsset.h"
#include "Engine/UI/Style/WidgetStyle.h"
#include "Engine/UI/WidgetTree/WidgetGeometry.h"

#include "Foundation/Reflection/PropertyInfo.h"

namespace sw
{
    namespace
    {
        struct UIWidgetSkinInternal
        {
            /** @brief 시트에서 푼 자리 하나(타입 · 부품 클래스 · 상태)의 값입니다. */
            struct Slot
            {
                const utf8*  _pTypeName{ nullptr };
                const utf8*  _pPart{ nullptr }; ///< 부품 클래스. nullptr 이면 위젯 자신
                UIStyleState _states{ UIStyleState::None };
                WidgetStyle  _value{};
                uint32       _setMask{ 0 }; ///< 정해진 필드(상태의 바탕 규칙까지)
                uint32       _ownMask{ 0 }; ///< 이 상태를 적은 규칙이 정한 필드
            };

            /** @brief 시트를 읽어 칸을 채우고 첫 빠진 칸을 기억합니다. */
            struct Reader
            {
                const UIStyleSheetAsset& _sheet;
                string                   _missing{}; ///< 첫 빠진 칸(`ButtonWidget:hover _backgroundColor`). 없으면 빈 글

                Slot find( const utf8* pTypeName, const utf8* pPart = nullptr, UIStyleState states = UIStyleState::None ) const
                {
                    Slot slot;
                    slot._pTypeName = pTypeName;
                    slot._pPart     = pPart;
                    slot._states    = states;
                    // 특정도가 낮은 것부터(상태 없는 규칙 → 상태 규칙) 쓴다. 규칙의 조건은 타입 · 부품 · 상태뿐이라 상태 비트가 많은 것이 특정도가 높다.
                    applyRules( slot, UIStyleState::None );
                    if ( states != UIStyleState::None )
                        applyRules( slot, states );
                    return slot;
                }

                template <auto Member, typename T>
                void read( const Slot& slot, T& outValue, bool bOwnState = false )
                {
                    static_assert( std::is_same_v<T, UIStyleValueOf<Member>>, "the value type must match the WidgetStyle member of this style field" );
                    const UIStyleField field = UIStyleFieldTable::of<Member>();
                    if ( ( ( bOwnState ? slot._ownMask : slot._setMask ) & UIStyleFieldTable::makeBit( field ) ) != 0 )
                        outValue = slot._value.*Member;
                    else
                        reportMissing( slot, field );
                }

                /** @brief 배경색과 모서리입니다. 상태 자리는 자기 규칙이 배경색을 적어야 한다 — 빠진 상태가 바탕 색을 말없이 빌리지 않게. */
                void readBrush( const Slot& slot, UIBrush& outBrush )
                {
                    read<&WidgetStyle::_backgroundColor>( slot, outBrush._color, slot._states != UIStyleState::None );
                    read<&WidgetStyle::_cornerRadius>( slot, outBrush._cornerRadius );
                }
                void readBorderBrush( const Slot& slot, UIBrush& outBrush )
                {
                    readBrush( slot, outBrush );
                    read<&WidgetStyle::_borderColor>( slot, outBrush._borderColor );
                    read<&WidgetStyle::_borderWidth>( slot, outBrush._borderWidth );
                }
                /** @brief 네 상태의 배경을 읽고 상태 없는 자리(`_normal` 의 것)를 돌려줍니다 — 같은 자리의 다른 칸(여백)을 이어 읽게 한다. */
                Slot readStateBrushes( const utf8* pTypeName, UIWidgetSkin::StateBrushes& outBrushes )
                {
                    const Slot normal = find( pTypeName );
                    readBrush( normal, outBrushes._normal );
                    readBrush( find( pTypeName, nullptr, UIStyleState::Hover ), outBrushes._hovered );
                    readBrush( find( pTypeName, nullptr, UIStyleState::Pressed ), outBrushes._pressed );
                    readBrush( find( pTypeName, nullptr, UIStyleState::Disabled ), outBrushes._disabled );
                    return normal;
                }
                void readArrow( const utf8* pTypeName, UIWidgetSkin::Arrow& outArrow )
                {
                    const Slot slot = find( pTypeName, "arrow" );
                    read<&WidgetStyle::_backgroundColor>( slot, outArrow._color );
                    float2 size{};
                    read<&WidgetStyle::_size>( slot, size );
                    outArrow._areaWidth = size._x;
                    read<&WidgetStyle::_opacity>( find( pTypeName, "arrow", UIStyleState::Disabled ), outArrow._disabledOpacity, true );
                }

            private:
                void applyRules( Slot& inoutSlot, UIStyleState states ) const
                {
                    const hashed_string typeName( inoutSlot._pTypeName );
                    for ( const UIStyleRule& rule : _sheet._listRule )
                    {
                        if ( rule._selector._listPart.size() != 1 )
                            continue;
                        const UIStyleRule::Selector::Part& part        = rule._selector._listPart[0];
                        const bool                         bPart       = inoutSlot._pPart == nullptr ? part._listClass.empty() : part._listClass.size() == 1 && part._listClass[0] == hashed_string( inoutSlot._pPart );
                        const bool                         bSameTarget = part._typeName == typeName && part._name.empty() && bPart;
                        if ( bSameTarget == false || part._stateMask != states )
                            continue;
                        for ( const UIStyleAssignment& assignment : rule._listAssignment )
                        {
                            UIStyleSheetAsset::applyAssignment( assignment, inoutSlot._value );
                            inoutSlot._setMask |= UIStyleFieldTable::makeBit( assignment._field );
                            if ( states == inoutSlot._states )
                                inoutSlot._ownMask |= UIStyleFieldTable::makeBit( assignment._field );
                        }
                    }
                }

                void reportMissing( const Slot& slot, UIStyleField field )
                {
                    if ( _missing.empty() == false )
                        return;
                    StringBuilder<constant::buffer::kMax128> builder;
                    builder.appendFormat( "%#%#%#", slot._pTypeName, slot._pPart != nullptr ? "." : "", slot._pPart != nullptr ? slot._pPart : "" );
                    for ( const UIStyleStateName& row : kArrUIStyleStateName )
                    {
                        if ( EnumUtil::hasAnyFlag( slot._states, row._state ) )
                            builder.appendFormat( ":%#", row._pName );
                    }
                    builder.appendFormat( " %#", UIStyleFieldTable::getProperty( field )._name.c_str() );
                    _missing = builder.toString();
                }
            };

            static expected<shared_ptr<const void>> parseSkin( string_view text, string_view path, const AssetComposeContext& context )
            {
                UIStyleSheetAsset sheet;
                expected<void>    parsed = UIStyleSheetAsset::parse( text, path, context, sheet );
                if ( parsed.has_value() == false )
                    return unexpected( parsed.error() );
                expected<UIWidgetSkin> skin = UIWidgetSkin::create( sheet );
                if ( skin.has_value() == false )
                    return unexpected( skin.error() );
                return shared_ptr<const void>( make_shared<UIWidgetSkin>( *skin ) );
            }
        };
    } // namespace

    expected<UIWidgetSkin> UIWidgetSkin::create( const UIStyleSheetAsset& sheet )
    {
        using Reader = UIWidgetSkinInternal::Reader;
        Reader       reader{ sheet };
        UIWidgetSkin skin;

        reader.read<&WidgetStyle::_padding>( reader.readStateBrushes( "ButtonWidget", skin._button._brush ), skin._button._padding );

        reader.read<&WidgetStyle::_padding>( reader.readStateBrushes( "CheckBoxWidget", skin._checkBox._brush ), skin._checkBox._padding );
        const UIWidgetSkinInternal::Slot checkBoxBox = reader.find( "CheckBoxWidget", "box" );
        reader.readBorderBrush( checkBoxBox, skin._checkBox._box );
        reader.read<&WidgetStyle::_size>( checkBoxBox, skin._checkBox._boxSize );
        reader.read<&WidgetStyle::_padding>( checkBoxBox, skin._checkBox._boxPadding );
        reader.read<&WidgetStyle::_opacity>( reader.find( "CheckBoxWidget", "box", UIStyleState::Disabled ), skin._checkBox._disabledOpacity, true );
        reader.readBrush( reader.find( "CheckBoxWidget", "mark" ), skin._checkBox._mark );
        float4 labelPadding{};
        reader.read<&WidgetStyle::_padding>( reader.find( "CheckBoxWidget", "label" ), labelPadding );
        skin._checkBox._labelGap = labelPadding._x;

        reader.read<&WidgetStyle::_padding>( reader.find( "ComboBoxWidget" ), skin._comboBox._padding );
        ComboBoxPopupStyle&              popup      = skin._comboBox._popup;
        const UIWidgetSkinInternal::Slot comboPopup = reader.find( "ComboBoxWidget", "popup" );
        reader.readBorderBrush( comboPopup, popup._background );
        reader.read<&WidgetStyle::_padding>( comboPopup, popup._padding );
        reader.read<&WidgetStyle::_shadowColor>( comboPopup, popup._shadowColor );
        reader.read<&WidgetStyle::_shadowOffset>( comboPopup, popup._shadowOffset );
        reader.read<&WidgetStyle::_shadowBlur>( comboPopup, popup._shadowBlur );
        float2                           optionSize{};
        float4                           optionCornerRadius{};
        const UIWidgetSkinInternal::Slot comboOption = reader.find( "ComboBoxWidget", "option" );
        reader.read<&WidgetStyle::_size>( comboOption, optionSize );
        reader.read<&WidgetStyle::_padding>( comboOption, popup._optionPadding );
        reader.read<&WidgetStyle::_cornerRadius>( comboOption, optionCornerRadius );
        popup._optionHeight       = optionSize._y;
        popup._optionCornerRadius = optionCornerRadius._x;
        reader.readArrow( "ComboBoxWidget", skin._comboBox._arrow );

        reader.read<&WidgetStyle::_padding>( reader.find( "RotatorWidget" ), skin._rotator._padding );
        reader.readArrow( "RotatorWidget", skin._rotator._arrow );

        float2 trackSize{};
        float2 thumbSize{};
        reader.read<&WidgetStyle::_size>( reader.find( "SliderWidget" ), skin._slider._size );
        reader.read<&WidgetStyle::_opacity>( reader.find( "SliderWidget", nullptr, UIStyleState::Disabled ), skin._slider._disabledOpacity, true );
        const UIWidgetSkinInternal::Slot sliderTrack = reader.find( "SliderWidget", "track" );
        reader.read<&WidgetStyle::_backgroundColor>( sliderTrack, skin._slider._trackColor );
        reader.read<&WidgetStyle::_size>( sliderTrack, trackSize );
        reader.read<&WidgetStyle::_backgroundColor>( reader.find( "SliderWidget", "fill" ), skin._slider._fillColor );
        const UIWidgetSkinInternal::Slot sliderThumb = reader.find( "SliderWidget", "thumb" );
        reader.read<&WidgetStyle::_backgroundColor>( sliderThumb, skin._slider._thumbColor );
        reader.read<&WidgetStyle::_size>( sliderThumb, thumbSize );
        skin._slider._trackThickness = trackSize._y;
        skin._slider._thumbSize      = thumbSize._x;

        float4                           progressCornerRadius{};
        const UIWidgetSkinInternal::Slot progressBar = reader.find( "ProgressBarWidget" );
        reader.read<&WidgetStyle::_size>( progressBar, skin._progressBar._size );
        reader.read<&WidgetStyle::_backgroundColor>( progressBar, skin._progressBar._backgroundColor );
        reader.read<&WidgetStyle::_cornerRadius>( progressBar, progressCornerRadius );
        reader.read<&WidgetStyle::_backgroundColor>( reader.find( "ProgressBarWidget", "fill" ), skin._progressBar._fillColor );
        skin._progressBar._cornerRadius = progressCornerRadius._x;

        float2                           caretSize{};
        float2                           underlineSize{};
        const UIWidgetSkinInternal::Slot textInput = reader.find( "TextInputWidget" );
        reader.readBorderBrush( textInput, skin._textInput._background );
        reader.read<&WidgetStyle::_padding>( textInput, skin._textInput._padding );
        reader.read<&WidgetStyle::_textColor>( textInput, skin._textInput._textColor );
        reader.read<&WidgetStyle::_textColor>( reader.find( "TextInputWidget", "hint" ), skin._textInput._hintColor );
        reader.read<&WidgetStyle::_backgroundColor>( reader.find( "TextInputWidget", "selection" ), skin._textInput._selectionColor );
        const UIWidgetSkinInternal::Slot textInputCaret = reader.find( "TextInputWidget", "caret" );
        reader.read<&WidgetStyle::_backgroundColor>( textInputCaret, skin._textInput._caretColor );
        reader.read<&WidgetStyle::_size>( textInputCaret, caretSize );
        reader.read<&WidgetStyle::_size>( reader.find( "TextInputWidget", "underline" ), underlineSize );
        skin._textInput._caretWidth         = caretSize._x;
        skin._textInput._underlineThickness = underlineSize._y;

        float4                           focusRingPadding{};
        const UIWidgetSkinInternal::Slot focusRing = reader.find( "Widget", "focusring" );
        reader.read<&WidgetStyle::_focusRingColor>( focusRing, skin._focusRing._color );
        reader.read<&WidgetStyle::_cornerRadius>( focusRing, skin._focusRing._cornerRadius );
        reader.read<&WidgetStyle::_borderWidth>( focusRing, skin._focusRing._width );
        reader.read<&WidgetStyle::_padding>( focusRing, focusRingPadding );
        skin._focusRing._outset = focusRingPadding._x;

        if ( reader._missing.empty() == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the engine widget skin sheet is missing a value", reader._missing } );
        return skin;
    }

    UIWidgetSkinSubsystem::UIWidgetSkinSubsystem()
        : _cache{ "UIWidgetSkin", "UI widget skin", &UIWidgetSkinInternal::parseSkin }
        , _skin{}
        , _onSkinChanged{}
        , _sheetReloadedSubscription{}
        , _assetCacheRegistration{}
    {
    }

    UIWidgetSkinSubsystem::~UIWidgetSkinSubsystem() = default;

    SubsystemInitResult UIWidgetSkinSubsystem::initializeSubsystem()
    {
        _assetCacheRegistration    = engine::EngineScopeUtil::getSubsystem<AssetManager>().getCacheRegistry().registerAssetCache( &_cache, AssetCacheRegistrationUtil::getReloadFunction<UITextAssetCache>() );
        _sheetReloadedSubscription = _cache.onReloaded().add( SW_DELEGATE_METHOD( UIAssetReloadedDelegate, &UIWidgetSkinSubsystem::onSheetReloaded, this ) );
        // 위젯은 겉모습 수치를 들지 않는다 — 시트가 없거나 칸이 빠지면 대신 쓸 값이 없으므로 기동을 멈춘다.
        return applySheet() ? SubsystemInitResult::Succeeded : SubsystemInitResult::Failed;
    }

    void UIWidgetSkinSubsystem::shutdownSubsystem()
    {
        _sheetReloadedSubscription.reset();
        _assetCacheRegistration.reset();
        _cache.clear();
        _skin.reset();
    }

    span<const utf8* const> UIWidgetSkinSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { AssetManager::kSubsystemName, EngineDefaultAssetsSubsystem::kSubsystemName };
        return kArrDependency;
    }

    const UIWidgetSkin& UIWidgetSkinSubsystem::loadSkin()
    {
        // 기동 단계보다 먼저 위젯을 만드는 길(헤드리스 작업 — 단위 테스트 · UI 문서 도구는 `Headless` 단계 안에서 돈다)은 같은 시트를 여기서 읽는다.
        if ( _skin == nullptr && applySheet() == false )
            FatalFormat::reportFatalError( "UIWidgetSkin: the engine widget skin sheet could not be loaded (see the log)" ); // 대신 쓸 값은 없다
        return *_skin;
    }

    void UIWidgetSkinSubsystem::onSheetReloaded( string_view /*sheetPath*/ )
    {
        if ( applySheet() )
            _onSkinChanged.broadcast();
    }

    bool UIWidgetSkinSubsystem::applySheet()
    {
        const string_view                sheetPath = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._uiWidgetSkin.get();
        expected<shared_ptr<const void>> skin      = _cache.loadAsset( sheetPath, AssetTagSet{} );
        if ( skin.has_value() == false )
        {
            SW_LOG_ERROR_ID( "UIWidgetSkin.SheetNotUsable", "[UI] Engine widget skin '%#': %#", sheetPath, skin.error() );
            return false;
        }
        _skin = static_pointer_cast<const UIWidgetSkin>( *skin );
        return true;
    }

    SW_ENGINE_SUBSYSTEM( UIWidgetSkinSubsystem, Startup, engine::kDefaultSubsystemFactory );
} // namespace sw
