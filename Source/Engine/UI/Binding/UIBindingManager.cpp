#include "pch.h"

#include "Engine/UI/Binding/UIBindingManager.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Localization/LocalizationSubsystem.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"
#include "Engine/Presentation/UIViewModel.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UserSettings/UserSettingsSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct UIBindingManagerInternal
        {
            /** @brief 형식 바인딩이 메시지 패턴에 값을 넣는 인자 이름입니다(`{value}`). */
            static constexpr utf8 kFormatArgumentName[] = "value";
            /** @brief 형식 키가 테이블에 없을 때의 패턴입니다(값 그대로). */
            static constexpr utf8 kFormatFallbackPattern[] = "{value}";

            /** @brief 값을 형식 인자로 담습니다. */
            static TextArgumentList makeFormatArguments( const UIBindingValue& value, const LocalizationSubsystem* pLocalization )
            {
                TextArgumentList arguments;
                if ( value._kind == ReflectBuiltinClass::Number && value._bInteger )
                    arguments.addInteger( kFormatArgumentName, static_cast<int64>( value._number ) );
                else if ( value._kind == ReflectBuiltinClass::Number )
                    arguments.addDecimal( kFormatArgumentName, value._number );
                else
                    arguments.addText( kFormatArgumentName, LocalizedText::resolve( pLocalization, value.toText() ) ); // 값이 키면(무기 이름) 함께 푼다 — 글 위젯은 포맷한 글 안의 키를 알 수 없다
                return arguments;
            }

            /** @brief 설정 바인딩이 범위와 선택지를 채우는 위젯 필드 이름입니다(슬라이더와 콤보의 PROPERTY 이며, 이름이 같은 위젯이면 모두 해당합니다). */
            static constexpr utf8 kValueProperty[]         = "_value";
            static constexpr utf8 kMinValueProperty[]      = "_minValue";
            static constexpr utf8 kMaxValueProperty[]      = "_maxValue";
            static constexpr utf8 kStepProperty[]          = "_step";
            static constexpr utf8 kSelectedIndexProperty[] = "_selectedIndex";
            static constexpr utf8 kOptionListProperty[]    = "_listOption";

            /** @brief 위젯 타입에 그 필드가 있으면 경로를 해석합니다(없으면 무효 경로이며 오류가 아닙니다). */
            static UIPropertyPath findOptionalPath( const TypeInfo& type, const utf8* pName )
            {
                UIPropertyPath path{};
                if ( UIBindingValue::resolvePath( type, pName, path ).has_value() == false )
                    path = UIPropertyPath{};
                return path;
            }

            /** @brief 범위 필드 하나(있으면)에 설정 정의의 숫자를 쓰고, 바뀌었으면 위젯에 알립니다. */
            static void writeRange( const UIPropertyPath& path, Widget& widget, float64 number, bool bInteger )
            {
                if ( path.isValid() && UIBindingValue::writeValue( path, &widget, UIBindingValue::makeNumber( number, bInteger ) ) )
                    widget.notifyPropertyWritten( path.getRootProperty() );
            }

            /** @brief 선택지에 보일 텍스트입니다(텍스트 키가 있으면 키, 없으면 값이며, 텍스트 위젯이 키로 해석합니다). */
            static const string& getOptionText( const UserSettingOption& option ) { return option._textKey.empty() ? option._value : option._textKey; }

            /** @brief 소스 종류와 필드 종류를 연결할 수 있는지 판정합니다. 같은 Other 타입끼리 연결하거나, 종류 변환이 가능해야 합니다. */
            static bool canBind( ReflectBuiltinClass sourceKind, const hashed_string& sourceTypeName, const UIPropertyPath& target )
            {
                if ( sourceKind == ReflectBuiltinClass::Other && target._kind == ReflectBuiltinClass::Other )
                    return sourceTypeName == target.getLeafTypeName();
                return UIBindingValue::canConvert( sourceKind, target._kind );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    UIBindingManager::UIBindingManager( UIScreen& screen )
        : _listBinding{}
        , _listError{}
        , _pScreen{ &screen }
        , _pViewModel{ nullptr }
        , _viewModelSubscription{}
        , _pSettings{ nullptr }
        , _settingsSubscription{}
        , _seenSerial{ 0 }
        , _polledCount{ 0 }
        , _bBound{ SW_FALSE }
        , _bApplying{ SW_FALSE }
        , _bSettingsChanged{ SW_FALSE }
    {
    }

    UIBindingManager::~UIBindingManager()
    {
        releaseViewModel();
        registerSettingsListener( nullptr );
    }

    void UIBindingManager::registerSettingsListener( UserSettingsSubsystem* pSettings )
    {
        if ( _pSettings == pSettings )
            return;
        _settingsSubscription.reset();
        _pSettings = pSettings;
        if ( _pSettings != nullptr )
            _settingsSubscription = _pSettings->registerEventListener( SW_DELEGATE_METHOD( UserSettingEventListener, &UIBindingManager::onSettingEvent, this ) );
    }

    void UIBindingManager::onSettingEvent( const UserSettingEvent& event )
    {
        (void)event; // 어느 설정이든 상관없이 처리한다. 사용 가능 여부(`enabledWhen`)는 다른 설정에 의존하므로 설정 바인딩을 모두 다시 읽는다
        _bSettingsChanged = SW_TRUE;
    }

    void UIBindingManager::setViewModel( UIViewModel* pViewModel )
    {
        if ( _pViewModel == pViewModel )
            return;
        releaseViewModel();
        _pViewModel = pViewModel;
        if ( _pViewModel != nullptr )
            _viewModelSubscription = _pViewModel->registerObserver( *this );
        _bBound = SW_FALSE;
    }

    void UIBindingManager::releaseViewModel()
    {
        _viewModelSubscription.reset();
        _pViewModel = nullptr;
    }

    void UIBindingManager::onViewModelDestroyed( UIViewModel& viewModel )
    {
        if ( _pViewModel != &viewModel )
            return;
        releaseViewModel();
        _bBound = SW_FALSE;
    }

    void UIBindingManager::update( const vector<UIBindingDef>& listBinding, const UIBindingContext& context )
    {
        _polledCount = 0;
        if ( _bBound == false )
        {
            bind( listBinding, context );
            for ( ActiveBinding& binding : _listBinding )
            {
                (void)apply( binding, context ); // 필드가 바뀌었는지는 위젯이 알림(`notifyPropertyWritten`)으로 안다
            }
            return;
        }
        const uint64 viewModelSerial = _pViewModel != nullptr ? _pViewModel->getChangeSerial() : 0;
        const bool   bViewModelMoved = viewModelSerial != _seenSerial;
        for ( ActiveBinding& binding : _listBinding )
        {
            switch ( binding._expression._source )
            {
                case UIBindingSource::ViewModel:
                {
                    const bool bReformat = context._bTextRevisionChanged && binding._expression._format.empty() == false;
                    if ( bViewModelMoved == false && bReformat == false )
                        break;
                    const uint64 fieldSerial   = _pViewModel->findFieldChangeSerial( binding._sourceField );
                    const bool   bFieldChanged = fieldSerial > _seenSerial && fieldSerial != binding._skipSerial;
                    if ( bReformat || bFieldChanged )
                        (void)apply( binding, context ); // 필드가 바뀌었는지는 위젯이 알림(`notifyPropertyWritten`)으로 안다
                    break;
                }
                case UIBindingSource::Poll:
                {
                    ++_polledCount;
                    const UIBindingValue polled         = UIBindingValue::readValue( binding._source, _pViewModel ); // 값으로 비교한다 — 대부분 프레임은 그대로이고 글은 쓸 때만 필요하다
                    const bool           bReformat      = context._bTextRevisionChanged && binding._expression._format.empty() == false;
                    const bool           bPollUnchanged = binding._bPollKnown && binding._lastPollValue.isSameValue( polled ) && bReformat == false;
                    if ( bPollUnchanged )
                        break;
                    (void)apply( binding, context ); // 필드가 바뀌었는지는 위젯이 알림(`notifyPropertyWritten`)으로 안다
                    break;
                }
                case UIBindingSource::Setting:
                {
                    const bool bReformat   = context._bTextRevisionChanged && binding._expression._format.empty() == false;
                    const bool bNeedsApply = _bSettingsChanged || binding._bDirty || bReformat;
                    if ( bNeedsApply )
                        (void)apply( binding, context ); // 필드가 바뀌었는지는 위젯이 알림(`notifyPropertyWritten`)으로 안다
                    break;
                }
            }
        }
        _seenSerial       = viewModelSerial;
        _bSettingsChanged = SW_FALSE;
    }

    void UIBindingManager::bind( const vector<UIBindingDef>& listBinding, const UIBindingContext& context )
    {
        _listBinding.clear();
        _listError.clear();
        _seenSerial       = _pViewModel != nullptr ? _pViewModel->getChangeSerial() : 0;
        _bSettingsChanged = SW_FALSE;
        for ( const UIBindingDef& desc : listBinding )
        {
            const expected<void> bound = bindOne( desc, context );
            if ( bound.has_value() )
                continue;
            const string&                            documentPath = _pScreen->getDocumentPath();
            string                                   message      = documentPath.empty() ? string( "(code)" ) : documentPath;
            StringBuilder<constant::buffer::kMax256> messagePart;
            messagePart.appendFormat( ":%#: binding '%#' on %#: %# '%#'", desc._sourceLine, desc._expression, desc._propertyPath, bound.error().message(), bound.error().detail() );
            message += messagePart.c_str();
            SW_LOG_ERROR_ID( "UIBindingManager.BindingInvalid", "[UI] %#", message.c_str() );
            _listError.push_back( std::move( message ) );
        }
        bool bUsesSettings = false;
        for ( const ActiveBinding& binding : _listBinding )
        {
            bUsesSettings = bUsesSettings || binding._expression._source == UIBindingSource::Setting;
        }
        registerSettingsListener( bUsesSettings ? context._pSettings : nullptr );
        _bBound = SW_TRUE;
    }

    expected<void> UIBindingManager::bindOne( const UIBindingDef& desc, const UIBindingContext& context )
    {
        ActiveBinding binding{};
        binding._widget       = desc._widget;
        binding._skipSerial   = 0;
        binding._bPollKnown   = false;
        binding._bDirty       = SW_FALSE;
        expected<void> parsed = UIBindingExpression::parse( desc._expression, binding._expression );
        if ( parsed.has_value() == false )
            return parsed;
        const Widget* pWidget = _pScreen->getTree().findWidgetByID( desc._widget );
        if ( pWidget == nullptr || pWidget->getTypeInfo() == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "the widget is not in the screen" } );
        expected<void> resolveWidgetTargetResult = UIBindingValue::resolveWidgetTarget( *pWidget->getTypeInfo(), desc._propertyPath, binding._target );
        if ( resolveWidgetTargetResult.has_value() == false )
            return resolveWidgetTargetResult;
        ReflectBuiltinClass sourceKind     = ReflectBuiltinClass::None;
        hashed_string       sourceTypeName = {};
        if ( binding._expression._source == UIBindingSource::Setting )
        {
            expected<void> setting = bindSetting( binding, *pWidget, context, sourceKind );
            if ( setting.has_value() == false )
                return setting;
        }
        else
        {
            // 뷰모델 소스는 뷰모델이 없으면 쉰다(오류가 아니며, `setViewModel` 이 다시 연결한다).
            if ( _pViewModel == nullptr || _pViewModel->getTypeInfo() == nullptr )
                return {};
            expected<void> resolved = UIBindingValue::resolvePath( *_pViewModel->getTypeInfo(), binding._expression._path, binding._source );
            if ( resolved.has_value() == false )
                return resolved;
            binding._sourceField = binding._source.getRootProperty()._name;
            sourceKind           = binding._source._kind;
            sourceTypeName       = binding._source.getLeafTypeName();
        }

        if ( binding._expression._converter.empty() == false )
        {
            const UIBindingConverter* pConverter = context._pConverters != nullptr ? context._pConverters->findConverter( binding._expression._converter ) : nullptr;
            if ( pConverter == nullptr )
                return unexpected( Error{ ErrorKind::NotFound, "unknown converter", binding._expression._converter.c_str() } );
            if ( UIBindingValue::canConvert( sourceKind, pConverter->_inputKind ) == false )
            {
                return unexpected( Error{ ErrorKind::InvalidArgument, "the converter does not take the source kind", pConverter->_name.c_str() }
                                       .appendDetail( " takes " )
                                       .appendDetail( getEnumName( pConverter->_inputKind ) )
                                       .appendDetail( ", the source is " )
                                       .appendDetail( getEnumName( sourceKind ) ) );
            }
            binding._converter = *pConverter;
            sourceKind         = pConverter->_outputKind;
        }
        if ( binding._expression._format.empty() == false )
            sourceKind = ReflectBuiltinClass::Text;
        if ( UIBindingManagerInternal::canBind( sourceKind, sourceTypeName, binding._target ) == false )
        {
            return unexpected( Error{ ErrorKind::InvalidArgument, "cannot bind the source to the field without a converter", getEnumName( sourceKind ) }
                                   .appendDetail( " '" )
                                   .appendDetail( sourceTypeName.c_str() )
                                   .appendDetail( "' to " )
                                   .appendDetail( getEnumName( binding._target._kind ) )
                                   .appendDetail( " '" )
                                   .appendDetail( binding._target.getLeafTypeName().c_str() )
                                   .appendDetail( "'" ) );
        }
        if ( binding._expression._mode == UIBindingMode::TwoWay )
        {
            const bool bTransformed  = binding._converter._pConvert != nullptr || binding._expression._format.empty() == false;
            const bool bConvertsBack = binding._expression._source == UIBindingSource::Setting
                                         ? UIBindingValue::canConvert( binding._target._kind, sourceKind )
                                         : UIBindingManagerInternal::canBind( binding._target._kind, binding._target.getLeafTypeName(), binding._source );
            if ( bTransformed || bConvertsBack == false )
                return unexpected( Error{ ErrorKind::InvalidArgument, "a TwoWay binding needs a field the widget value converts back to (no converter or format)" } );
        }
        if ( build::kShipping && binding._expression._source == UIBindingSource::Poll )
        {
            SW_LOG_WARNING_ID( "UIBindingManager.PollBindingShippedBuild", "[UI] %#:%#: poll binding '%#' in a shipped build - use {bind:} with field notification", _pScreen->getDocumentPath().c_str(),
                               desc._sourceLine, desc._expression.c_str() );
        }
        _listBinding.push_back( std::move( binding ) );
        return {};
    }

    bool UIBindingManager::transform( const ActiveBinding& binding, const UIBindingContext& context, UIBindingValue& inoutValue ) const
    {
        if ( binding._converter._pConvert != nullptr )
        {
            UIBindingValue converted{};
            if ( binding._converter._pConvert( inoutValue, converted ) == false )
                return false;
            inoutValue = std::move( converted );
        }
        if ( binding._expression._format.empty() == false )
        {
            const TextArgumentList arguments = UIBindingManagerInternal::makeFormatArguments( inoutValue, context._pLocalization );
            if ( context._pLocalization != nullptr )
            {
                inoutValue = UIBindingValue::makeText( context._pLocalization->getFormattedString( binding._expression._format, arguments,
                                                                                                   UIBindingManagerInternal::kFormatFallbackPattern ) );
            }
            else
            {
                inoutValue = UIBindingValue::makeText( inoutValue.toText() );
            }
        }
        return true;
    }

    expected<void> UIBindingManager::bindSetting( ActiveBinding& binding, const Widget& widget, const UIBindingContext& context, ReflectBuiltinClass& outSourceKind ) const
    {
        if ( context._pSettings == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "no user settings service" } );
        binding._sourceField       = hashed_string( binding._expression._path );
        const UserSettingDef* pDef = context._pSettings->findSetting( binding._sourceField );
        if ( pDef == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "unknown setting", binding._expression._path } );
        const hashed_string& leafName = binding._target.getLeafProperty()._name;
        const TypeInfo&      type     = *widget.getTypeInfo();
        switch ( pDef->_type )
        {
            case UserSettingKind::Bool:
            {
                outSourceKind = ReflectBuiltinClass::Bool;
                break;
            }
            case UserSettingKind::Int:
            case UserSettingKind::Float:
            {
                outSourceKind = ReflectBuiltinClass::Number;
                if ( leafName == hashed_string( UIBindingManagerInternal::kValueProperty ) )
                {
                    binding._rangeMin  = UIBindingManagerInternal::findOptionalPath( type, UIBindingManagerInternal::kMinValueProperty );
                    binding._rangeMax  = UIBindingManagerInternal::findOptionalPath( type, UIBindingManagerInternal::kMaxValueProperty );
                    binding._rangeStep = UIBindingManagerInternal::findOptionalPath( type, UIBindingManagerInternal::kStepProperty );
                }
                break;
            }
            case UserSettingKind::Enum:
            {
                // 콤보에서 고른 항목이면 선택지 순번을, 아니면 보일 텍스트(텍스트 키)를 쓴다.
                const bool bIndex = leafName == hashed_string( UIBindingManagerInternal::kSelectedIndexProperty ) &&
                                    binding._target._kind == ReflectBuiltinClass::Number;
                outSourceKind = bIndex ? ReflectBuiltinClass::Number : ReflectBuiltinClass::Text;
                if ( bIndex )
                    binding._optionList = UIBindingManagerInternal::findOptionalPath( type, UIBindingManagerInternal::kOptionListProperty );
                break;
            }
            case UserSettingKind::KeyBinding:
            case UserSettingKind::String:
            {
                outSourceKind = ReflectBuiltinClass::Text;
                break;
            }
            case UserSettingKind::Count:
            {
                break;
            }
        }
        return {};
    }

    UIBindingValue UIBindingManager::readSetting( const ActiveBinding& binding, Widget& widget, const UIBindingContext& context )
    {
        UserSettingsSubsystem* pSettings = context._pSettings;
        const UserSettingDef*  pDef      = pSettings != nullptr ? pSettings->findSetting( binding._sourceField ) : nullptr;
        if ( pDef == nullptr )
            return {};
        widget.setEnabled( pSettings->isSettingEnabled( binding._sourceField ) );
        const string_view text = pSettings->getValue( binding._sourceField );
        switch ( pDef->_type )
        {
            case UserSettingKind::Bool:
            {
                bool bValue = false;
                (void)StringUtil::tryParseBool( text, bValue ); // 값은 정규화되어 있다(true, false)
                return UIBindingValue::makeBool( bValue );
            }
            case UserSettingKind::Int:
            case UserSettingKind::Float:
            {
                // 범위를 값보다 먼저 쓴다. 위젯이 값을 범위로 제한하기 때문이다.
                const bool bInteger = pDef->_type == UserSettingKind::Int;
                UIBindingManagerInternal::writeRange( binding._rangeMin, widget, pDef->_minValue, bInteger );
                UIBindingManagerInternal::writeRange( binding._rangeMax, widget, pDef->_maxValue, bInteger );
                UIBindingManagerInternal::writeRange( binding._rangeStep, widget, pDef->_step, bInteger );
                float64 number = 0.0;
                (void)StringUtil::parseDouble( text, number ); // 값은 정규화되어 있다(가장 짧은 왕복 표기)
                return UIBindingValue::makeNumber( number, bInteger );
            }
            case UserSettingKind::Enum:
            {
                vector<UserSettingOption> listOption;
                pSettings->collectChoices( binding._sourceField, listOption );
                if ( binding._target._kind != ReflectBuiltinClass::Number )
                {
                    for ( const UserSettingOption& option : listOption )
                    {
                        if ( option._value == text )
                            return UIBindingValue::makeText( UIBindingManagerInternal::getOptionText( option ) );
                    }
                    return UIBindingValue::makeText( text );
                }
                // 선택지 목록(텍스트 키)을 고른 항목보다 먼저 쓴다.
                // 원소 타입은 캐스트할 C++ 타입의 내장 자리(`ReflectBuiltinOf<string>`)로 묻는다 — 이름 리터럴을 두지 않는다.
                const bool bTextOptionList = binding._optionList.isValid() &&
                                             binding._optionList.getLeafProperty().resolveElementFacts( engine::getSubsystem<TypeRegistry>() )._builtinIndex == ReflectBuiltinOf<string>::kIndex;
                if ( bTextOptionList )
                {
                    vector<string>* pList = binding._optionList.getLeafProperty().getValuePointer<vector<string>>( binding._optionList.findLeafOwner( &widget ) );
                    vector<string>  listText;
                    for ( const UserSettingOption& option : listOption )
                    {
                        listText.push_back( UIBindingManagerInternal::getOptionText( option ) );
                    }
                    if ( pList != nullptr && *pList != listText )
                    {
                        *pList = std::move( listText );
                        widget.notifyPropertyWritten( binding._optionList.getRootProperty() );
                    }
                }
                for ( uint32 index = 0; index < static_cast<uint32>( listOption.size() ); ++index )
                {
                    if ( listOption[index]._value == text )
                        return UIBindingValue::makeNumber( index, true );
                }
                return UIBindingValue::makeNumber( static_cast<float64>( constant::invalid_index::kUint32 ), true );
            }
            case UserSettingKind::KeyBinding:
            case UserSettingKind::String:
            {
                return UIBindingValue::makeText( text );
            }
            case UserSettingKind::Count:
            {
                break;
            }
        }
        return {};
    }

    void UIBindingManager::writeSetting( ActiveBinding& binding, const Widget& widget )
    {
        const UserSettingDef* pDef = _pSettings != nullptr ? _pSettings->findSetting( binding._sourceField ) : nullptr;
        if ( pDef == nullptr )
            return;
        const UIBindingValue value = UIBindingValue::readValue( binding._target, &widget );
        // 결과는 보지 않는다. 보정되었든(Clamped) 거절됐든(Rejected, Disabled) 다음 단계가 설정 값을 다시 읽어 위젯에 쓴다.
        binding._bDirty = SW_TRUE;
        switch ( pDef->_type )
        {
            case UserSettingKind::Bool:
            {
                (void)_pSettings->setPendingBoolValue( binding._sourceField, value.toBool() );
                break;
            }
            case UserSettingKind::Int:
            {
                (void)_pSettings->setPendingIntValue( binding._sourceField, MathUtil::roundToInt<int32>( value.toNumber() ) );
                break;
            }
            case UserSettingKind::Float:
            {
                (void)_pSettings->setPendingFloatValue( binding._sourceField, static_cast<float32>( value.toNumber() ) );
                break;
            }
            case UserSettingKind::Enum:
            {
                if ( value._kind != ReflectBuiltinClass::Number )
                {
                    (void)_pSettings->setPendingValue( binding._sourceField, value.toText() );
                    break;
                }
                vector<UserSettingOption> listOption;
                _pSettings->collectChoices( binding._sourceField, listOption );
                const float64 index = value.toNumber();
                if ( 0.0 <= index && index < static_cast<float64>( listOption.size() ) )
                    (void)_pSettings->setPendingValue( binding._sourceField, listOption[static_cast<uint32>( index )]._value );
                break;
            }
            case UserSettingKind::KeyBinding:
            case UserSettingKind::String:
            {
                (void)_pSettings->setPendingValue( binding._sourceField, value.toText() );
                break;
            }
            case UserSettingKind::Count:
            {
                break;
            }
        }
    }

    bool UIBindingManager::apply( ActiveBinding& binding, const UIBindingContext& context )
    {
        Widget*    pWidget           = _pScreen->getTree().findWidgetByID( binding._widget );
        const bool bSetting          = binding._expression._source == UIBindingSource::Setting;
        const bool bViewModelMissing = bSetting == false && _pViewModel == nullptr;
        if ( pWidget == nullptr || bViewModelMissing )
            return false;
        _bApplying           = SW_TRUE; // 범위, 선택지, 사용 가능 여부도 쓴다
        binding._bDirty      = SW_FALSE;
        UIBindingValue value = bSetting ? readSetting( binding, *pWidget, context ) : UIBindingValue::readValue( binding._source, _pViewModel );
        _bApplying           = SW_FALSE;
        if ( binding._expression._source == UIBindingSource::Poll )
        {
            binding._lastPollValue = value;
            binding._bPollKnown    = true;
        }
        if ( transform( binding, context, value ) == false )
            return false;
        if ( value._kind == ReflectBuiltinClass::Other && binding._target._kind == ReflectBuiltinClass::Text )
            value._kind = ReflectBuiltinClass::Text;
        _bApplying          = SW_TRUE;
        const bool bChanged = UIBindingValue::writeValue( binding._target, pWidget, value );
        if ( bChanged )
            pWidget->notifyPropertyWritten( binding._target.getRootProperty() );
        _bApplying = SW_FALSE;
        return bChanged;
    }

    void UIBindingManager::onWidgetValueEdited( Widget& widget, const hashed_string& propertyName )
    {
        if ( _bApplying )
            return;
        for ( ActiveBinding& binding : _listBinding )
        {
            const bool bMatches = binding._widget == widget.getID() && binding._expression._mode == UIBindingMode::TwoWay &&
                                  binding._target.isValid() && binding._target.getRootProperty()._name == propertyName; // 낡은 경로(타입 재등록)는 맞추지 않는다
            if ( bMatches == false )
                continue;
            if ( binding._expression._source == UIBindingSource::Setting )
            {
                writeSetting( binding, widget );
                continue;
            }
            if ( _pViewModel == nullptr )
                continue;
            if ( UIBindingValue::copyValue( binding._target, &widget, binding._source, _pViewModel ) == false )
                continue;
            _pViewModel->notifyFieldChanged( binding._sourceField );
            binding._skipSerial = _pViewModel->getChangeSerial();
        }
    }
} // namespace sw

namespace sw
{
    namespace
    {
        struct UIBindingExpressionInternal
        {
            /** @brief 종류 이름을 소스로 읽습니다. 식 문법의 낱말(`{bind:…}`, WPF `{Binding}` 자리)이라 열거자 이름과 철자가 달라 이 표가 정본이다. */
            [[nodiscard]] static bool tryParseSource( string_view kind, UIBindingSource& outSource )
            {
                if ( kind == "bind" )
                    outSource = UIBindingSource::ViewModel;
                else if ( kind == "poll" )
                    outSource = UIBindingSource::Poll;
                else if ( kind == "setting" )
                    outSource = UIBindingSource::Setting;
                else
                    return false;
                return true;
            }

            /** @brief `키=값` 하나를 식에 적습니다. */
            [[nodiscard]] static expected<void> applyOption( string_view option, UIBindingExpression& outExpression )
            {
                string_view key;
                string_view value;
                if ( StringUtil::trySplitKeyValue( option, key, value ) == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "a binding option is not key=value", option } );
                if ( value.empty() )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "a binding option has no value", key } );
                if ( key == "mode" )
                {
                    const optional<UIBindingMode> mode = tryParseEnum<UIBindingMode>( value );
                    if ( mode.has_value() == false )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "unknown binding mode (OneWay, TwoWay - case-sensitive)", value } );
                    outExpression._mode = *mode;
                    return {};
                }
                if ( key == "format" )
                {
                    outExpression._format = hashed_string( value );
                    return {};
                }
                if ( key == "converter" )
                {
                    outExpression._converter = hashed_string( value );
                    return {};
                }
                return unexpected( Error{ ErrorKind::InvalidArgument, "unknown binding option (mode, format, converter)", key } );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    expected<void> UIBindingExpression::parse( string_view text, UIBindingExpression& outExpression )
    {
        outExpression                  = UIBindingExpression{};
        const string_view whole        = StringUtil::trim( text );
        const bool        bNotEnclosed = whole.size() < 2 || whole.front() != '{' || whole.back() != '}';
        if ( bNotEnclosed )
            return unexpected( Error{ ErrorKind::InvalidArgument, "binding expression must be enclosed in { }", whole } );
        const string_view body  = whole.substr( 1, whole.size() - 2 );
        const size_t      colon = body.find( ':' );
        if ( colon == string_view::npos )
            return unexpected( Error{ ErrorKind::InvalidArgument, "binding expression has no kind (bind:, poll:, setting:)", whole } );
        const string_view kind = StringUtil::trim( body.substr( 0, colon ) );
        if ( UIBindingExpressionInternal::tryParseSource( kind, outExpression._source ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "unknown binding kind (bind, poll, setting)", kind } );
        if ( outExpression._source == UIBindingSource::Setting )
            outExpression._mode = UIBindingMode::TwoWay;

        string_view rest    = body.substr( colon + 1 );
        size_t      comma   = rest.find( ',' );
        outExpression._path = string( StringUtil::trim( rest.substr( 0, comma ) ) );
        if ( outExpression._path.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "binding expression has an empty path", whole } );
        while ( comma != string_view::npos )
        {
            rest                      = rest.substr( comma + 1 );
            comma                     = rest.find( ',' );
            const string_view option  = StringUtil::trim( rest.substr( 0, comma ) );
            expected<void>    applied = UIBindingExpressionInternal::applyOption( option, outExpression );
            if ( applied.has_value() == false )
                return applied;
        }
        return {};
    }
} // namespace sw
