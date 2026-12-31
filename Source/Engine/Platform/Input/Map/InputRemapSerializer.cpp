#include "pch.h"

#include "Engine/Platform/Input/Map/InputRemapSerializer.h"

#include "Core/Container/EnumArray.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Platform/Input/Core/InputKeyTable.h"
#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/Map/InputMapParams.h"
#include "Engine/Platform/Input/RawInputEvent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

/**
 * @file InputRemapSerializer.cpp
 * @brief 플레이어 키 리매핑 파일(`<UserBindings>`)의 쓰기 · 읽기, 수정 키 이름 표, 맵 정의와 함께 쓰는 `<action>` 원소 읽기 · 쓰기(`InputMapXML`)를 구현합니다.
 * @details 파일은 `<action name>` 아래 바인딩 원소들이고, 맵 정의와 같은 원소 · 같은 스키마(`InputMapParams.h`)다. 바인딩마다 레이어와 트리거를 적는다.
 */

namespace sw
{
    /** @brief `<vector2d>` 입니다. 네 방향 키로 2D 값을 합성한다. */
    REFLECT()
    struct InputMapVector2DParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        Key _up{ Key::Unknown };
        PROPERTY( Required )
        Key _down{ Key::Unknown };
        PROPERTY( Required )
        Key _left{ Key::Unknown };
        PROPERTY( Required )
        Key _right{ Key::Unknown };
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _deadzone{ 0.0f };
        PROPERTY()
        hashed_string _layer{};
    };

    /** @brief `<stick>` 입니다. 패드 스틱의 2D 값(또는 `axis` 로 한 성분). */
    REFLECT()
    struct InputMapStickParams
    {
        REFLECT_BODY();

        PROPERTY( Min = 0, Max = kMaxGamepadPadIndex )
        int32 _pad{ 0 };
        /** @brief 안쪽 데드존입니다. 적지 않으면 엔진 입력 설정 `_stickDeadzone` 을 따르고, 그 바인딩만 다른 값이 필요할 때 적는다(UI 내비게이션 스틱). */
        PROPERTY( Min = 0.0, Max = 1.0 )
        optional<float32> _deadzone{};
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _outerDeadzone{ 1.0f };
        PROPERTY( Min = 0.0 )
        float32 _responseExponent{ 1.0f };
        PROPERTY()
        float32 _scaleX{ 1.0f };
        PROPERTY()
        float32 _scaleY{ 1.0f };
        PROPERTY()
        GamepadStick _stick{ GamepadStick::Left };
        PROPERTY()
        bool _bScaleByDelta{ SW_FALSE };
        PROPERTY()
        GamepadStickAxis _axis{ GamepadStickAxis::Both };
        PROPERTY()
        hashed_string _layer{};
    };

    /** @brief `<mouseDelta>` · `<mouseWheel>` 입니다. `scale` 은 감도 배율(1 = 픽셀 · 한 칸 그대로)이다. */
    REFLECT()
    struct InputMapMouseAxisParams
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _scale{ 1.0f };
        PROPERTY()
        hashed_string _layer{};
    };

    /** @brief `<gyro>` 입니다. 패드 자이로가 돈 각(도)에 `scale` 을 곱해 2D 이동량을 냅니다. */
    REFLECT()
    struct InputMapGyroParams
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _scale{ 1.0f };
        /** @brief 이 각속도(도/초)보다 느린 움직임은 버립니다. */
        PROPERTY( Min = 0.0 )
        float32 _deadzone{ 1.0f };
        /** @brief 조준 중을 판정할 액션입니다. 그 액션이 눌린(토글이면 켜진) 동안만 읽습니다. 적지 않으면 늘 읽습니다. */
        PROPERTY()
        hashed_string _hold{};
        PROPERTY( Min = 0, Max = kMaxGamepadPadIndex )
        int32 _pad{ 0 };
        PROPERTY()
        hashed_string _layer{};
    };

    /** @brief `<virtualJoystick>` 입니다. 마우스 버튼을 누른 채 끌면 가상 스틱이 된다(온스크린 스틱 프로토타이핑). */
    REFLECT()
    struct InputMapVirtualJoystickParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        MouseButton _button{ MouseButton::Left };
        /** @brief 끌기 반경(픽셀)입니다. 화면 크기 · 손가락 크기에 따라 게임이 정하는 값이라 적어야 한다. */
        PROPERTY( Required, Min = 1.0 )
        float32 _radius{ 0.0f };
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _deadzone{ 0.0f };
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _outerDeadzone{ 1.0f };
        PROPERTY()
        hashed_string _layer{};
    };

    /** @brief `<anyKey>` 입니다("아무 키나 누르세요"). */
    REFLECT()
    struct InputMapAnyKeyParams
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _layer{};
    };

    /** @brief `<action>` 하나를 읽는 동안의 문맥입니다. */
    struct InputMapBindingReadContext
    {
        InputMapDef&            _def;
        hashed_string           _action;
        hashed_string           _layer;   ///< 액션의 레이어 — 바인딩이 `layer` 를 적지 않으면 이것
        optional<ActionTrigger> _trigger; ///< 액션의 trigger — 적지 않았으면 비어 있다
        ValidationContext&      _issues;  ///< 이 액션을 읽는 문서의 검사 문맥
        bool&                   _bValid;

        /** @brief 바인딩의 레이어입니다(바인딩 → 액션). 없는 레이어는 바인딩 등록(`InputMapDef::addBinding`)이 만든다. */
        hashed_string resolveLayer( const hashed_string& written ) const { return written.empty() ? _layer : written; }
        /** @brief 바인딩의 trigger 입니다. 바인딩 → 액션 → @p fallback 순서다(단일 키 · 조합은 Pressed, 축 합성은 Down). */
        ActionTrigger resolveTrigger( const optional<ActionTrigger>& written, ActionTrigger fallback ) const
        {
            if ( written.has_value() )
                return *written;
            return _trigger.has_value() ? *_trigger : fallback;
        }
        /** @brief 바인딩 하나를 더한 뒤 공통 칸(이름 · 발화 시간 · 반전 · 탭 수)을 겁니다. 더하지 못했으면 아무것도 하지 않습니다. */
        void applyCommon( uint32 countBefore, const InputMapBindingParams& params ) const
        {
            if ( _def.getBindingCount( _action ) <= countBefore )
                return;
            if ( params._name.empty() == false && _def.setBindingName( _action, countBefore, params._name ) == false )
            {
                _issues.addError( "InputMapXML.BindingNameRepeated", "action '%#' names two bindings '%#'", _action.c_str(), params._name.c_str() );
                _bValid = false;
            }
            if ( params._time > Duration{} )
                (void)_def.setBindingTriggerTime( _action, countBefore, params._time ); // 바로 위에서 바인딩이 있음을 확인했다
            if ( params._bNegate )
                (void)_def.setBindingNegate( _action, countBefore, true );
            if ( params._taps != InputMapBindingParams{}._taps )
                (void)_def.setBindingTapCount( _action, countBefore, static_cast<uint8>( params._taps ) );
        }
        /** @brief 바인딩을 넣지 못한 까닭을 오류로 남깁니다. */
        void reject( const XMLNode& element, string_view reason ) const
        {
            _issues.addError( "InputMapXML.BindingRejected", "action '%#' <%#> %# - binding dropped", _action.c_str(), element.getName(), reason );
            _bValid = false;
        }
    };

    namespace
    {
        struct InputRemapSerializerInternal
        {
            static constexpr const utf8* kRootElement    = "UserBindings";
            static constexpr const utf8* kArrRootChild[] = { "action" };

            /** @brief 원소 하나를 스키마로 읽습니다(자식 원소는 없어야 한다). */
            template <typename TParams>
            [[nodiscard]] static PropertyReadResult<TParams> readLeaf( const XMLNode& element, const InputMapBindingReadContext& context )
            {
                PropertyReadResult<TParams> result = XMLFields::readProperties<TParams>( element, context._issues );
                // 레이어는 바인딩 → 액션 → 감싼 `<layer>` 차례로 찾고, 셋 다 비면 오류다. 맵 전체 기본 레이어를 두면 파일만 보고 바인딩의 레이어를 알 수 없다.
                if ( result._bValid && context.resolveLayer( result._value._layer ).empty() )
                {
                    context._issues.addError( "InputMapXML.BindingLayerMissing", "action '%#' <%#> names no layer - write layer=\"...\" on the action or the binding, or put the action in <layer name=...>",
                                              context._action.c_str(), element.getName() );
                    result._bValid = false;
                }
                context._bValid = result._bValid && context._bValid;
                return result;
            }

            /** @brief 장치 @p source 의 이름 @p name 을 슬롯으로 읽습니다. 모르는 이름이면 false 입니다. */
            [[nodiscard]] static bool tryReadSlot( InputDeviceType source, string_view name, int32 pad, InputKey& outSlot )
            {
                const InputDeviceTypeInfo* pInfo = InputDeviceTypeInfo::find( source );
                if ( pInfo == nullptr || pInfo->_pFindControl == nullptr )
                    return false;
                const optional<InputKey> slot = pInfo->_pFindControl( name, static_cast<uint8>( pad ) );
                if ( slot.has_value() == false )
                    return false;
                outSlot = *slot;
                return true;
            }

            /** @brief 슬롯의 장치와 이름입니다. 이름 붙일 수 없는 장치면 false 입니다. */
            [[nodiscard]] static bool tryNameSlot( const InputKey& slot, InputDeviceType& outSource, string& outName, int32& outPad )
            {
                const InputDeviceTypeInfo* pInfo = InputDeviceTypeInfo::find( slot._deviceType );
                if ( pInfo == nullptr || pInfo->_pFindControl == nullptr )
                    return false;
                outSource = slot._deviceType;
                outName   = pInfo->_pMakeControlName( slot._controlIndex );
                outPad    = pInfo->_bPadIndex ? static_cast<int32>( slot._deviceIndex ) : 0;
                return true;
            }

            /** @brief 바인딩 원소가 함께 적는 칸(레이어 · 이름 · 발화 시간 · 반전 · 탭 수)을 채웁니다. */
            static void fillCommon( const ActionBinding& binding, InputMapBindingParams& outParams )
            {
                outParams._layer   = binding._layer;
                outParams._name    = binding._name;
                outParams._time    = binding._triggerTime;
                outParams._bNegate = binding._bNegate;
                outParams._taps    = binding._tapCount;
            }

            /** @brief 바인딩 원소 이름 표입니다(`BindingTypes::toName` 을 종류 차례로 — 단일 슬롯과 단축키가 같은 `bind` 라 한 이름이 두 번 든다). */
            static EnumArray<BindingType, const utf8*> makeElementNames()
            {
                EnumArray<BindingType, const utf8*> arrName;
                for ( const BindingType type : EnumRange<BindingType>{} )
                {
                    arrName[type] = BindingTypes::toName( type );
                }
                return arrName;
            }

            static void readElement( const XMLNode& element, const InputMapBindingReadContext& context )
            {
                const optional<BindingType> type = BindingTypes::fromName( string_view{ element.getName() } );
                if ( type.has_value() == false )
                    return;                                                 // 모르는 원소는 readAction 이 오류로 적었다
                BindingTypes::find( *type )->_pReadXML( element, context ); // `fromName` 은 표의 종류만 돌려준다
            }

            /** @brief 바인딩 하나를 원소로 씁니다. */
            [[nodiscard]] static bool writeBinding( const XMLNode& actionNode, const hashed_string& action, const ActionBinding& binding )
            {
                // 조합 키 · 2D 합성 · 가상 조이스틱 원소는 슬롯을 키 · 마우스 버튼 이름으로만 적는다. 다른 장치 슬롯을 그대로 캐스트하면 엉뚱한 키가 저장된다.
                // 맵 API(bind* · rebind*)는 이런 바인딩을 만들지 않는다. 이 검사는 값으로 받은 바인딩(`writeActionElement`)까지 막는 마지막 자리다.
                const uint32 slotCount = BindingTypes::getConflictSlotCount( binding._type );
                for ( uint32 slotIndex = 0; slotIndex < slotCount; ++slotIndex )
                {
                    if ( BindingTypes::canHoldSlot( binding._type, binding._arrSlot[slotIndex] ) )
                        continue;
                    SW_LOG_ERROR_ID( "InputMapXML.BindingSlotNotWritable", "액션 '%#' 의 '%#' 바인딩 슬롯 %# 은 '%#' 라 이 형식이 적지 못한다 - 저장하지 않는다", action.c_str(),
                                     BindingTypes::toName( binding._type ), slotIndex, InputKey::toText( binding._arrSlot[slotIndex] ).c_str() );
                    return false;
                }
                const BindingTypes::TypeInfo* pInfo = BindingTypes::find( binding._type );
                if ( pInfo != nullptr && pInfo->_pWriteXML( actionNode, binding ) )
                    return true;
                SW_LOG_ERROR_ID( "InputMapXML.BindingNotWritable", "Action '%#' has a %# binding the input map format cannot name (two devices or an unnamed device) - not saved", action.c_str(),
                                 BindingTypes::toName( binding._type ) );
                return false;
            }

            /** @brief `modifier` 속성 글자(`Ctrl`, `Ctrl+Shift` …)를 수정 키 마스크로 읽습니다. 모르는 이름 · 빈 글 · 같은 이름 두 번이면 false 입니다. */
            static bool tryParseModifierNames( string_view text, ModifierKey& outModifierMask )
            {
                outModifierMask = ModifierKey::None;
                while ( true )
                {
                    const size_t      plusIndex = text.find( '+' );
                    const string_view token     = text.substr( 0, plusIndex );
                    ModifierKey       bit       = ModifierKey::None;
                    for ( const ModifierKeyTable::Info& entry : ModifierKeyTable::kArrInfo )
                    {
                        if ( StringUtil::equals( token, entry._pName, TextCase::IgnoreCase ) )
                            bit = entry._bit;
                    }
                    if ( bit == ModifierKey::None || EnumUtil::hasAnyFlag( outModifierMask, bit ) )
                        return false;
                    outModifierMask |= bit;
                    if ( plusIndex == string_view::npos )
                        return true;
                    text = text.substr( plusIndex + 1 );
                }
            }
        };
    } // namespace

    void InputMapBindingXML::readBind( const XMLNode& element, const InputMapBindingReadContext& context )
    {
        auto [params, bParamsRead] = InputRemapSerializerInternal::readLeaf<InputMapBindParams>( element, context );
        if ( bParamsRead == false )
            return;
        const uint32        countBefore = context._def.getBindingCount( context._action );
        const hashed_string layer       = context.resolveLayer( params._layer );
        const ActionTrigger trigger     = context.resolveTrigger( params._trigger, ActionTrigger::Pressed );
        const bool          bStickCode  = params._code == "LeftStick" || params._code == "RightStick";
        if ( params._modifier.empty() == false )
        {
            // `modifier` 가 있으면 단축키다(수정 키 마스크 + 키, 정확 일치 — `InputMapDef::bindShortcut`). 두 키 조합은 `<chord>` 다.
            ModifierKey modifierMask = ModifierKey::None;
            const Key   key          = InputKeyTable::findKeyByName( params._code );
            const bool  bKnownKey    = params._source == InputDeviceType::Keyboard && key != Key::Unknown;
            if ( bKnownKey == false || InputRemapSerializerInternal::tryParseModifierNames( params._modifier, modifierMask ) == false )
            {
                context.reject( element, "is not a key shortcut (modifier is Ctrl, Shift, Alt, Super joined by '+')" );
                return;
            }
            context._def.bindShortcut( context._action, key, modifierMask, trigger, layer );
        }
        else if ( params._source == InputDeviceType::Gamepad && bStickCode )
        {
            context._def.bindGamepadStick2D( context._action, params._code == "RightStick" ? GamepadStick::Right : GamepadStick::Left, params._deadzone, layer, static_cast<uint8>( params._pad ) );
        }
        else
        {
            InputKey slot{};
            if ( InputRemapSerializerInternal::tryReadSlot( params._source, params._code, params._pad, slot ) == false )
            {
                context.reject( element, "names an unknown code for its source" );
                return;
            }
            context._def.bind( context._action, slot, trigger, layer );
        }
        context.applyCommon( countBefore, params );
    }

    void InputMapBindingXML::readAxis1D( const XMLNode& element, const InputMapBindingReadContext& context )
    {
        auto [params, bParamsRead] = InputRemapSerializerInternal::readLeaf<InputMapAxis1DParams>( element, context );
        if ( bParamsRead == false )
            return;
        InputKey   negative{};
        InputKey   positive{};
        const bool bNamed = params._source != InputDeviceType::Mouse && InputRemapSerializerInternal::tryReadSlot( params._source, params._negative, params._pad, negative ) &&
                            InputRemapSerializerInternal::tryReadSlot( params._source, params._positive, params._pad, positive );
        if ( bNamed == false )
        {
            context.reject( element, "needs two known keys or two known gamepad buttons" );
            return;
        }
        // 축 값은 trigger 와 관계없이 누르는 동안 읽힌다. trigger 는 액션 발화(누를 때마다 한 칸 등)만 정한다.
        const uint32 countBefore = context._def.getBindingCount( context._action );
        context._def.bindAxis1DComposite( context._action, negative, positive, context.resolveLayer( params._layer ), context.resolveTrigger( params._trigger, ActionTrigger::Down ) );
        context.applyCommon( countBefore, params );
    }

    void InputMapBindingXML::readChord( const XMLNode& element, const InputMapBindingReadContext& context )
    {
        auto [params, bParamsRead] = InputRemapSerializerInternal::readLeaf<InputMapChordParams>( element, context );
        if ( bParamsRead == false )
            return;
        const uint32 countBefore = context._def.getBindingCount( context._action );
        context._def.bindChord( context._action, params._modifier, params._trigger, context.resolveTrigger( params._triggerMode, ActionTrigger::Pressed ), context.resolveLayer( params._layer ) );
        context.applyCommon( countBefore, params );
    }

    void InputMapBindingXML::readVector2D( const XMLNode& element, const InputMapBindingReadContext& context )
    {
        auto [params, bParamsRead] = InputRemapSerializerInternal::readLeaf<InputMapVector2DParams>( element, context );
        if ( bParamsRead )
            context._def.bindVector2D( context._action, params._up, params._down, params._left, params._right, params._deadzone, context.resolveLayer( params._layer ) );
    }

    void InputMapBindingXML::readStick( const XMLNode& element, const InputMapBindingReadContext& context )
    {
        auto [params, bParamsRead] = InputRemapSerializerInternal::readLeaf<InputMapStickParams>( element, context );
        if ( bParamsRead )
        {
            context._def.bindGamepadStick2D( context._action, params._stick, params._deadzone, context.resolveLayer( params._layer ), static_cast<uint8>( params._pad ), params._outerDeadzone,
                                             params._responseExponent, float2{ params._scaleX, params._scaleY }, params._bScaleByDelta, params._axis );
        }
    }

    void InputMapBindingXML::readMouseDelta( const XMLNode& element, const InputMapBindingReadContext& context )
    {
        auto [params, bParamsRead] = InputRemapSerializerInternal::readLeaf<InputMapMouseAxisParams>( element, context );
        if ( bParamsRead )
            context._def.bindMouseDelta( context._action, params._scale, context.resolveLayer( params._layer ) );
    }

    void InputMapBindingXML::readMouseWheel( const XMLNode& element, const InputMapBindingReadContext& context )
    {
        auto [params, bParamsRead] = InputRemapSerializerInternal::readLeaf<InputMapMouseAxisParams>( element, context );
        if ( bParamsRead )
            context._def.bindMouseWheel( context._action, params._scale, context.resolveLayer( params._layer ) );
    }

    void InputMapBindingXML::readVirtualJoystick( const XMLNode& element, const InputMapBindingReadContext& context )
    {
        auto [params, bParamsRead] = InputRemapSerializerInternal::readLeaf<InputMapVirtualJoystickParams>( element, context );
        if ( bParamsRead )
            context._def.bindVirtualJoystick2D( context._action, params._button, params._radius, params._deadzone, context.resolveLayer( params._layer ), params._outerDeadzone );
    }

    void InputMapBindingXML::readAnyKey( const XMLNode& element, const InputMapBindingReadContext& context )
    {
        auto [params, bParamsRead] = InputRemapSerializerInternal::readLeaf<InputMapAnyKeyParams>( element, context );
        // `bindAnyKey` 는 Pressed 로 고정한다. 액션에 적은 다른 trigger 는 조용히 버리지 않는다.
        const bool bIgnoredTrigger = context._trigger.has_value() && *context._trigger != ActionTrigger::Pressed;
        if ( bIgnoredTrigger )
        {
            SW_LOG_WARNING_ID( "Input.AnyKeyTriggerIgnored", "Action '%#' sets trigger '%#', but its anyKey binding always fires on press - the trigger is ignored for it", context._action.c_str(),
                               EnumNameCache::getEnumName( *context._trigger ) );
        }
        if ( bParamsRead )
            context._def.bindAnyKey( context._action, context.resolveLayer( params._layer ) );
    }

    void InputMapBindingXML::readGyro( const XMLNode& element, const InputMapBindingReadContext& context )
    {
        auto [params, bParamsRead] = InputRemapSerializerInternal::readLeaf<InputMapGyroParams>( element, context );
        if ( bParamsRead )
            context._def.bindGamepadGyro( context._action, params._scale, params._deadzone, params._hold, context.resolveLayer( params._layer ), static_cast<uint8>( params._pad ) );
    }

    bool InputMapBindingXML::writeBind( const XMLNode& actionNode, const ActionBinding& binding )
    {
        InputMapBindParams params;
        InputRemapSerializerInternal::fillCommon( binding, params );
        params._trigger = binding._trigger;
        if ( InputRemapSerializerInternal::tryNameSlot( binding._arrSlot[0], params._source, params._code, params._pad ) == false )
            return false;
        if ( binding._type == BindingType::Shortcut )
            params._modifier = InputRemapSerializer::formatModifierNames( binding._modifierMask );
        XMLFields::writeProperties( actionNode.appendChild( BindingTypes::toName( binding._type ) ), params );
        return true;
    }

    bool InputMapBindingXML::writeAxis1D( const XMLNode& actionNode, const ActionBinding& binding )
    {
        InputMapAxis1DParams params;
        InputRemapSerializerInternal::fillCommon( binding, params );
        params._trigger = binding._trigger;
        InputDeviceType positiveSource{};
        int32           positivePad{ 0 };
        const bool      bNamed      = InputRemapSerializerInternal::tryNameSlot( binding._arrSlot[0], params._source, params._negative, params._pad ) &&
                                      InputRemapSerializerInternal::tryNameSlot( binding._arrSlot[1], positiveSource, params._positive, positivePad );
        const bool      bSameDevice = positiveSource == params._source && positivePad == params._pad;
        const bool      bOneDevice  = bNamed && bSameDevice;
        if ( bOneDevice == false || params._source == InputDeviceType::Mouse )
            return false; // 두 장치에 걸친 축은 이 형식이 이름 붙이지 못한다
        XMLFields::writeProperties( actionNode.appendChild( BindingTypes::toName( binding._type ) ), params );
        return true;
    }

    bool InputMapBindingXML::writeChord( const XMLNode& actionNode, const ActionBinding& binding )
    {
        InputMapChordParams params;
        InputRemapSerializerInternal::fillCommon( binding, params );
        params._modifier    = static_cast<Key>( binding._arrSlot[0]._controlIndex );
        params._trigger     = static_cast<Key>( binding._arrSlot[1]._controlIndex );
        params._triggerMode = binding._trigger;
        XMLFields::writeProperties( actionNode.appendChild( BindingTypes::toName( binding._type ) ), params );
        return true;
    }

    bool InputMapBindingXML::writeVector2D( const XMLNode& actionNode, const ActionBinding& binding )
    {
        InputMapVector2DParams params;
        params._up       = static_cast<Key>( binding._arrSlot[0]._controlIndex );
        params._down     = static_cast<Key>( binding._arrSlot[1]._controlIndex );
        params._left     = static_cast<Key>( binding._arrSlot[2]._controlIndex );
        params._right    = static_cast<Key>( binding._arrSlot[3]._controlIndex );
        params._deadzone = binding._deadzone;
        params._layer    = binding._layer;
        XMLFields::writeProperties( actionNode.appendChild( BindingTypes::toName( binding._type ) ), params );
        return true;
    }

    bool InputMapBindingXML::writeStick( const XMLNode& actionNode, const ActionBinding& binding )
    {
        InputMapStickParams params;
        params._stick            = binding._stick;
        params._pad              = static_cast<int32>( binding._deviceIndex );
        params._deadzone         = binding._stickDeadzone;
        params._outerDeadzone    = binding._outerDeadzone;
        params._responseExponent = binding._responseExponent;
        params._scaleX           = binding._axisScale._x;
        params._scaleY           = binding._axisScale._y;
        params._bScaleByDelta    = binding._bScaleByDelta;
        params._axis             = binding._stickAxis;
        params._layer            = binding._layer;
        XMLFields::writeProperties( actionNode.appendChild( BindingTypes::toName( binding._type ) ), params );
        return true;
    }

    bool InputMapBindingXML::writeMouseAxis( const XMLNode& actionNode, const ActionBinding& binding )
    {
        InputMapMouseAxisParams params;
        params._scale = binding._scale;
        params._layer = binding._layer;
        XMLFields::writeProperties( actionNode.appendChild( BindingTypes::toName( binding._type ) ), params );
        return true;
    }

    bool InputMapBindingXML::writeVirtualJoystick( const XMLNode& actionNode, const ActionBinding& binding )
    {
        InputMapVirtualJoystickParams params;
        params._button        = static_cast<MouseButton>( binding._arrSlot[0]._controlIndex );
        params._radius        = binding._scale;
        params._deadzone      = binding._deadzone;
        params._outerDeadzone = binding._outerDeadzone;
        params._layer         = binding._layer;
        XMLFields::writeProperties( actionNode.appendChild( BindingTypes::toName( binding._type ) ), params );
        return true;
    }

    bool InputMapBindingXML::writeAnyKey( const XMLNode& actionNode, const ActionBinding& binding )
    {
        InputMapAnyKeyParams params;
        params._layer = binding._layer;
        XMLFields::writeProperties( actionNode.appendChild( BindingTypes::toName( binding._type ) ), params );
        return true;
    }

    bool InputMapBindingXML::writeGyro( const XMLNode& actionNode, const ActionBinding& binding )
    {
        InputMapGyroParams params;
        params._scale    = binding._scale;
        params._deadzone = binding._deadzone;
        params._pad      = static_cast<int32>( binding._deviceIndex );
        params._layer    = binding._layer;
        params._hold     = binding._holdAction;
        XMLFields::writeProperties( actionNode.appendChild( BindingTypes::toName( binding._type ) ), params );
        return true;
    }

    bool InputRemapSerializer::save( const InputMapDef& def, const AbsolutePath& filePath )
    {
        if ( filePath.empty() )
            return false;

        XMLDocument   doc;
        const XMLNode root          = doc.appendRoot( InputRemapSerializerInternal::kRootElement );
        bool          bAllWritten   = true;
        uint32        remappedCount = 0;
        for ( const hashed_string& actionName : def.getActionNames() )
        {
            if ( def.isActionRemapped( actionName ) == false )
                continue;
            ++remappedCount;
            bAllWritten = InputMapXML::writeAction( root, def, actionName ) && bAllWritten;
        }
        // 바꾼 것이 없으면 파일을 남기지 않는다. 빈 파일이 남으면 다음 기동이 읽을 것도 없는 파일을 연다.
        if ( remappedCount == 0 )
            return FileUtil::exists( filePath ) == false || FileUtil::removeFile( filePath ).has_value();
        return bAllWritten && DataDocumentUtil::saveCompleteToFile( doc, filePath );
    }

    bool InputRemapSerializer::load( InputMap& map, const AbsolutePath& filePath )
    {
        // 재배치하지 않은 플레이어는 파일이 없다. 그것은 실패가 아니다.
        if ( filePath.empty() || FileUtil::exists( filePath ) == false )
            return true;

        // 사용자 바인딩은 `save` 가 디스크에 쓴 플레이어 파일이다. 에셋 id 가 아니므로 디스크 입구로 읽는다.
        XMLDocument doc;
        if ( doc.loadFromFile( filePath ) == false )
        {
            SW_LOG_WARNING_ID( "InputRemapSerializer.UserBindingsUnreadable", "사용자 바인딩 '%#' 을 읽지 못했다 - 기본 바인딩으로 둔다", filePath.str() );
            return false;
        }
        const XMLNode root = doc.getRoot( InputRemapSerializerInternal::kRootElement );
        if ( root.isValid() == false )
        {
            SW_LOG_WARNING_ID( "InputRemapSerializer.UserBindingsNoRoot", "사용자 바인딩 '%#' 에 <%#> 뿌리가 없다 - 기본 바인딩으로 둔다", filePath.str(), InputRemapSerializerInternal::kRootElement );
            return false;
        }

        // 따로 둔 정의에 읽고, 파일 전체가 맞을 때만 대상 맵에 옮긴다. 깨진 파일이 키 몇 개만 바꾼 맵을 남기지 않는다.
        ValidationContext context( filePath.str() );
        bool              bValid = root.reportUnknownChildren( InputRemapSerializerInternal::kArrRootChild, context );
        InputMapDef       read;
        for ( const XMLNode actionNode : root.children( "action" ) )
        {
            InputMapXML::readAction( read, actionNode, hashed_string{}, context, bValid ); // `save` 가 바인딩마다 레이어를 적는다
        }
        if ( bValid == false )
            context.addError( "InputRemapSerializer.UserBindingsInvalidAttribute", "the user bindings have invalid attribute values (listed above)" );
        (void)context.report();
        if ( bValid == false )
            return false;
        // 낡은 액션(에셋에서 지웠거나 바인딩 수 · 레이어가 바뀐 것)은 그 액션만 기본으로 둔다. 나머지 재배치까지 버리면 에셋을 고칠 때마다 플레이어 설정이 사라진다.
        (void)map.applyUserBindings( read, filePath.str() );
        return true;
    }

    string InputRemapSerializer::formatModifierNames( ModifierKey modifierMask )
    {
        string text;
        for ( const ModifierKeyTable::Info& entry : ModifierKeyTable::kArrInfo )
        {
            if ( EnumUtil::hasAnyFlag( modifierMask, entry._bit ) == false )
                continue;
            if ( text.empty() == false )
                text += "+";
            text += entry._pName;
        }
        return text;
    }

    bool InputMapXML::tryReadActionParams( const XMLNode& actionNode, ValidationContext& context, InputMapActionParams& outParams, bool& inoutbValid )
    {
        const EnumArray<BindingType, const utf8*> arrElementName = InputRemapSerializerInternal::makeElementNames(); // 포인터 몇 개 — 액션마다 만들어도 싸다
        auto [params, bProperties]                               = XMLFields::readProperties<InputMapActionParams>( actionNode, context, nullptr, &XMLFields::isChildReadByCaller );
        const bool bChildren                                     = actionNode.reportUnknownChildren( arrElementName, context );
        if ( bProperties == false || bChildren == false )
        {
            inoutbValid = false;
            return false;
        }
        outParams = params;
        return true;
    }

    void InputMapXML::readAction( InputMapDef& def, const XMLNode& actionNode, const hashed_string& inheritedLayer, ValidationContext& context, bool& inoutbValid )
    {
        InputMapActionParams params;
        if ( tryReadActionParams( actionNode, context, params, inoutbValid ) == false )
            return;
        if ( def.hasAction( params._name ) )
        {
            context.addError( "InputMap.InputMapDefinesActionMap", "defines action '%#' that the map already has", params._name.c_str() );
            inoutbValid = false;
            return;
        }
        readActionBindings( def, actionNode, params, inheritedLayer, context, inoutbValid );
    }

    void InputMapXML::readActionBindings( InputMapDef& def, const XMLNode& actionNode, const InputMapActionParams& params, const hashed_string& inheritedLayer, ValidationContext& context,
                                          bool& inoutbValid )
    {
        using Internal = InputRemapSerializerInternal;
        // 값 종류를 적은 액션은 바인딩보다 먼저 만든다. 바인딩 없이 이름만 있는 액션(에디터의 "Add Action")도 다시 읽혀야 하기 때문이다.
        if ( params._valueType.has_value() )
            def.createAction( params._name, *params._valueType );
        // 레이어는 바인딩 → 액션 → 감싼 `<layer>` 차례로 찾는다. 셋 다 빈 바인딩은 그 바인딩을 읽는 자리(`readLeaf`)가 오류로 알린다.
        const hashed_string actionLayer = params._layer.empty() ? inheritedLayer : params._layer;
        if ( actionLayer.empty() == false )
            def.referenceLayer( actionLayer );

        // 연속 값 바인딩(`InputMapDef::bind…` 이 Down 으로 고정하는 종류)은 매 프레임 읽는 값이다. 다른 trigger 는 조용히 버리지 않고 경고한다.
        bool bContinuous = false;
        for ( const BindingType type : EnumRange<BindingType>{} )
        {
            const bool bElement = BindingTypes::find( type )->_bContinuous && actionNode.findChild( BindingTypes::toName( type ) ).isValid();
            bContinuous         = bContinuous || bElement;
        }
        const bool bOtherTrigger = params._trigger.has_value() && *params._trigger != ActionTrigger::Down;
        if ( bOtherTrigger && bContinuous )
        {
            SW_LOG_WARNING_ID( "Input.ContinuousTriggerIgnored",
                               "Action '%#' sets trigger '%#', but its vector2d/stick/mouseDelta/mouseWheel/virtualJoystick/gyro bindings are continuous values read every frame - the trigger is ignored for them",
                               params._name.c_str(), EnumNameCache::getEnumName( *params._trigger ) );
        }

        const InputMapBindingReadContext action{ def, params._name, actionLayer, params._trigger, context, inoutbValid };
        for ( const XMLNode element : actionNode.children() )
        {
            Internal::readElement( element, action );
        }
    }

    bool InputMapXML::writeAction( const XMLNode& parent, const InputMapDef& def, const hashed_string& action )
    {
        const InputMapDef::ActionDef* pAction = def.findAction( action );
        if ( pAction == nullptr )
        {
            SW_LOG_ERROR_ID( "InputMapXML.ActionMissing", "Action '%#' is not in the map - not saved", action.c_str() );
            return false;
        }
        return writeActionElement( parent, "action", action, pAction->_valueType, pAction->makeCurrentBindings() );
    }

    bool InputMapXML::writeActionElement( const XMLNode& parent, const utf8* pElementName, const hashed_string& action, InputActionValueType valueType, const vector<ActionBinding>& listBinding )
    {
        InputMapActionParams params;
        params._name             = action;
        params._valueType        = valueType; // 값 종류는 늘 쓴다 — 다시 읽을 때 바인딩이 정한 값과 어긋나지 않게
        const XMLNode actionNode = parent.appendChild( pElementName );
        XMLFields::writeProperties( actionNode, params );
        bool bAllWritten = true;
        for ( const ActionBinding& binding : listBinding )
        {
            bAllWritten = InputRemapSerializerInternal::writeBinding( actionNode, action, binding ) && bAllWritten;
        }
        return bAllWritten;
    }
} // namespace sw

#include "InputRemapSerializer.cpp.gen.inl"
