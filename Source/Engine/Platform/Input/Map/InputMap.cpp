#include "pch.h"

#include "Engine/Platform/Input/Map/InputMap.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Content/AssetReadOrigin.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/ActionBinding.h"
#include "Engine/Platform/Input/Map/InputMapParams.h"
#include "Engine/Platform/Input/Map/InputRemapSerializer.h"
#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Platform/Input/Virtual/VirtualCursor.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

/**
 * @file InputMap.cpp
 * @brief InputMap 의 정의 데이터(수명 주기, 바인딩 등록, 레이어 스택, 리바인드, 정의 조회), XML 정의 · 묶음의 로드와 저장, 평가기(매 프레임 update 상태 머신)와 상태 조회를 구현합니다.
 *
 * 바인딩 종류 표(`BindingKinds`)는 ActionBinding.cpp 다.
 * 맵이 들고 있거나 맵을 읽는 협력 클래스 — 앞의 둘(InputActionBuffer · InputAccessibilitySettings)은 이 파일 끝에 정의가 있다.
 *  - InputActionBuffer: 선입력 버퍼링과 격투 게임식 커맨드 시퀀스, 패턴 판정(맵이 들고 프레임마다 진행).
 *  - InputGlyphResolver: 액션을 UI 프롬프트 문자열("[ E ]" 등)로 바꾸는 글리프 조회(상태 없음).
 *  - InputAccessibilitySettings: 감도 · 축 반전 · 데드존 · 토글 액션(맵이 들고, 맵을 다시 읽어도 남는다).
 *  - InputRemapSerializer: 플레이어 리매핑 파일(`<UserBindings>`)의 쓰기 · 읽기. 두 형식이 함께 쓰는 `<action>` 원소 읽기 · 쓰기는 InputMapXML(스키마 InputMapParams.h).
 */

namespace sw
{
    namespace
    {
        struct InputMapInternal
        {
            /**
             * @brief 다시 잡으려는 슬롯과 겹치는 이 바인딩의 슬롯 번호입니다. 겹치지 않으면 없음입니다.
             * @details 키 하나로 다시 잡는 슬롯이 있는 종류(단일 슬롯, Chord 의 방아쇠, Shortcut)는 그 슬롯만 본다. Chord 의 수식 키(Ctrl)는
             *          다른 액션이 단독으로 써도 겹침이 아니다. 그런 슬롯이 없는 합성 축과 2D 합성은 키를 점유하는 모든 슬롯을 본다(그 부분이 맞바뀌거나 비워진다).
             */
            [[nodiscard]] static optional<uint32> findConflictingSlot( const ActionBinding& binding, const InputKey& slot )
            {
                if ( const optional<uint32> rebindSlot = BindingKinds::findRebindSlotIndex( binding._kind ) )
                {
                    if ( binding._arrSlot[*rebindSlot] == slot )
                        return *rebindSlot;
                    return nullopt;
                }
                const uint32 slotCount = BindingKinds::getConflictSlotCount( binding._kind );
                for ( uint32 slotIndex = 0; slotIndex < slotCount; ++slotIndex )
                {
                    if ( binding._arrSlot[slotIndex] == slot )
                        return slotIndex;
                }
                return nullopt;
            }

            /** @brief 키 하나로 다시 잡을 슬롯 번호입니다. 종류가 키 하나로 못 바꾸거나 `slot` 을 담지 못하면 알리고 nullopt 를 줍니다. */
            [[nodiscard]] static optional<uint32> findRebindTargetSlot( const hashed_string& action, uint32 bindIndex, const ActionBinding& binding, const InputKey& slot )
            {
                optional<uint32> foundSlotIndex = BindingKinds::findRebindSlotIndex( binding._kind );
                if ( foundSlotIndex.has_value() == false )
                {
                    SW_LOG_WARNING_ID( "InputMap.RebindBindingBindingOne", "rebind: binding %# of '%#' is a '%#' binding - one key cannot replace it (bind it again, or edit its parts)", bindIndex,
                                       action.c_str(), BindingKinds::toName( binding._kind ) );
                    return nullopt;
                }
                if ( BindingKinds::canHoldSlot( binding._kind, slot ) == false )
                {
                    SW_LOG_WARNING_ID( "InputMap.RebindSlotWrongDevice", "rebind: '%#' 의 바인딩 %# 은 '%#' 종류라 '%#' 를 담지 못한다 - 바꾸지 않는다", action.c_str(), bindIndex, BindingKinds::toName( binding._kind ),
                                       InputKey::toText( slot ).c_str() );
                    return nullopt;
                }
                return foundSlotIndex;
            }

            /** @brief 바인딩에서 키 하나로 다시 잡는 슬롯을 읽습니다. 그런 슬롯이 없는 종류면 false 입니다. */
            [[nodiscard]] static bool readRebindSlot( const ActionBinding& binding, InputKey& outSlot )
            {
                const optional<uint32> foundSlotIndex = BindingKinds::findRebindSlotIndex( binding._kind );
                if ( foundSlotIndex.has_value() == false )
                    return false;
                outSlot = binding._arrSlot[*foundSlotIndex];
                return true;
            }

            static void logSameLayerConflict( string_view sourceName, const hashed_string& action, const hashed_string& other, const hashed_string& layer )
            {
                SW_LOG_ERROR_ID( "InputMap.InputMapActionUsesSame", "InputMap %#: action '%#' uses the same input as '%#' in layer '%#' - one press would fire both", sourceName, action.c_str(), other.c_str(),
                                 layer.c_str() );
            }

            static void logEmptySourceList()
            {
                SW_LOG_ERROR_ID( "InputMap.BundleEmpty", "InputMap: a bundle needs at least one map" );
            }

            [[nodiscard]] static bool saveDocument( XMLDocument& doc, const AbsolutePath& absPath )
            {
                if ( doc.saveCompleteToFile( absPath ) )
                    return true;
                SW_LOG_ERROR_ID( "InputMap.CouldNotWriteInputMap", "Could not write InputMap %#", absPath.str() );
                return false;
            }

            /** @brief 축마다 따로 데드존을 적용합니다(Axial). */
            static float32 applyAxialDeadzone( float32 rawAxis, float32 inDeadzone, float32 outDeadzone, float32 responseExponent )
            {
                return ( rawAxis > 0.0f ? 1.0f : -1.0f ) * StickDeadzone::shapeMagnitude( MathUtil::abs( rawAxis ), inDeadzone, outDeadzone, responseExponent );
            }
        };
    } // namespace

    InputMap::InputMap()
        : _pInput{ nullptr }
        , _def{}
        , _pLoadedSourceList{}
        , _listLayerStack{}
        , _listLayerEnable{}
        , _bindingRevision{ 0 }
        , _lastLayerRequestID{ 0 }
        , _actionBuffer{}
        , _nextGeneration{ 1 }
        , _accessibility{}
        , _pAccessibilitySource{ nullptr }
        , _totalElapsedTime{ 0.0f }
        , _lastDeltaSeconds{ 0.0f }
        , _userDevices{}
        , _bSuppressBaseActionOnChord{ SW_TRUE }
        , _bKeyboardFocusIgnored{ SW_FALSE }
        , _bReadsToolKeyboard{ SW_FALSE }
        , _bReadsToolShortcut{ SW_FALSE }
        , _reservedFlags{ 0 }
        , _layerSubscriptions{ SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &InputMap::releaseLayer, this ) }
        , _listPendingDispatch{}
    {
    }

    void InputMap::clear()
    {
        _def = MapDef{}; // 레이어 칸은 남긴다. 넣은 쪽(폰 · 미니게임)이 살아 있고, 다시 읽은 맵의 같은 이름 레이어에 다시 듣는다
        resetFrameState();
    }

    void InputMap::resetFrameState()
    {
        ++_bindingRevision;
        _actionBuffer.clear();
        _totalElapsedTime = 0.0f;
        _lastDeltaSeconds = 0.0f;
    }

    void InputMap::createAction( const hashed_string& action, InputActionValueType valueType )
    {
        if ( action.empty() )
            return;
        getOrCreateAction( hashed_string( action ), valueType );
    }

    ActionBinding InputMap::beginBinding( const hashed_string& action, BindingKind kind, ActionTrigger trigger, const hashed_string& layer )
    {
        SW_ASSERT( layer.empty() == false ); // 레이어는 부르는 쪽이 정한다 — 맵이 채우는 기본 레이어는 없다
        ensureLayer( layer );
        ensureActionListed( action );

        ActionBinding binding{};
        binding._layer            = layer;
        binding._kind             = kind;
        binding._trigger          = trigger;
        binding._cachedLayerIndex = _def._mapLayer.find( layer )->second;
        return binding;
    }

    void InputMap::commitBinding( const hashed_string& action, InputActionValueType valueType, const ActionBinding& binding )
    {
        ActionEntry& entry = getOrCreateAction( action, valueType );
        entry._listBinding.push_back( BindingEntry{ binding, binding, makeBindingState( binding ) } );
        ++_bindingRevision;
    }

    void InputMap::bind( const hashed_string& action, InputKey slot, ActionTrigger trigger, const hashed_string& layer )
    {
        if ( action.empty() )
            return;

        ActionBinding binding = beginBinding( action, BindingKind::SingleSlot, trigger, layer );
        binding._arrSlot[0]   = slot;
        commitBinding( action, InputActionValueType::Boolean, binding );
    }

    void InputMap::bind( const hashed_string& action, Key key, ActionTrigger trigger, const hashed_string& layer )
    {
        if ( key == Key::Unknown )
            return;
        bind( action, InputKey::fromKey( key ), trigger, layer );
    }

    void InputMap::bind( const hashed_string& action, GamepadButton button, ActionTrigger trigger, const hashed_string& layer )
    {
        if ( button == GamepadButton::Count )
            return;
        bind( action, InputKey::fromGamepadButton( button ), trigger, layer );
    }

    void InputMap::bind( const hashed_string& action, MouseButton mouse, ActionTrigger trigger, const hashed_string& layer )
    {
        if ( mouse == MouseButton::Count )
            return;
        bind( action, InputKey::fromMouseButton( mouse ), trigger, layer );
    }

    void InputMap::bindAxis1DComposite( const hashed_string& action, Key negativeKey, Key positiveKey, const hashed_string& layer, ActionTrigger trigger )
    {
        bindAxis1DComposite( action, InputKey::fromKey( negativeKey ), InputKey::fromKey( positiveKey ), layer, trigger );
    }

    void InputMap::bindAxis1DComposite( const hashed_string& action, InputKey negativeSlot, InputKey positiveSlot, const hashed_string& layer, ActionTrigger trigger )
    {
        if ( action.empty() )
            return;

        ActionBinding binding = beginBinding( action, BindingKind::Axis1DComposite, trigger, layer );
        binding._arrSlot[0]   = negativeSlot;
        binding._arrSlot[1]   = positiveSlot;
        commitBinding( action, InputActionValueType::Axis1D, binding );
    }

    void InputMap::bindVector2D( const hashed_string& action, Key up, Key down, Key left, Key right, float32 deadzone, const hashed_string& layer )
    {
        if ( action.empty() )
            return;

        ActionBinding binding = beginBinding( action, BindingKind::Vector2DComposite, ActionTrigger::Down, layer );
        binding._arrSlot[0]   = InputKey::fromKey( up );
        binding._arrSlot[1]   = InputKey::fromKey( down );
        binding._arrSlot[2]   = InputKey::fromKey( left );
        binding._arrSlot[3]   = InputKey::fromKey( right );
        binding._deadzone     = deadzone;
        commitBinding( action, InputActionValueType::Axis2D, binding );
    }

    void InputMap::bindGamepadStick2D( const hashed_string& action, GamepadStick stick, optional<float32> deadzone, const hashed_string& layer, uint8 padIndex, float32 outerDeadzone, float32 responseExponent,
                                       float2 axisScale, bool bScaleByDelta, GamepadStickAxis axis )
    {
        if ( action.empty() )
            return;

        ActionBinding binding     = beginBinding( action, BindingKind::GamepadStick2D, ActionTrigger::Down, layer );
        binding._deviceIndex      = padIndex;
        binding._stick            = stick;
        binding._stickAxis        = axis;
        binding._stickDeadzone    = std::move( deadzone );
        binding._outerDeadzone    = outerDeadzone;
        binding._responseExponent = responseExponent;
        binding._axisScale        = axisScale;
        binding._bScaleByDelta    = bScaleByDelta;
        commitBinding( action, axis == GamepadStickAxis::Both ? InputActionValueType::Axis2D : InputActionValueType::Axis1D, binding );
    }

    void InputMap::bindMouseDelta( const hashed_string& action, float32 sensitivity, const hashed_string& layer )
    {
        if ( action.empty() )
            return;

        ActionBinding binding = beginBinding( action, BindingKind::MouseDelta2D, ActionTrigger::Down, layer );
        binding._scale        = sensitivity;
        commitBinding( action, InputActionValueType::Axis2D, binding );
    }

    void InputMap::bindGamepadGyro( const hashed_string& action, float32 scale, float32 deadzone, const hashed_string& holdAction, const hashed_string& layer, uint8 padIndex )
    {
        if ( action.empty() )
            return;

        ActionBinding binding = beginBinding( action, BindingKind::GamepadGyro2D, ActionTrigger::Down, layer );
        binding._scale        = scale;
        binding._deadzone     = deadzone;
        binding._deviceIndex  = padIndex;
        binding._holdAction   = holdAction;
        commitBinding( action, InputActionValueType::Axis2D, binding );
    }

    void InputMap::bindMouseWheel( const hashed_string& action, float32 scale, const hashed_string& layer )
    {
        if ( action.empty() )
            return;

        ActionBinding binding = beginBinding( action, BindingKind::MouseWheel1D, ActionTrigger::Down, layer );
        binding._scale        = scale;
        commitBinding( action, InputActionValueType::Axis1D, binding );
    }

    void InputMap::bindVirtualJoystick2D( const hashed_string& action, MouseButton activationButton, float32 radius, float32 deadzone, const hashed_string& layer, float32 outerDeadzone )
    {
        if ( action.empty() || activationButton == MouseButton::Count )
            return;

        ActionBinding binding  = beginBinding( action, BindingKind::VirtualJoystick2D, ActionTrigger::Down, layer );
        binding._arrSlot[0]    = InputKey::fromMouseButton( activationButton );
        binding._deadzone      = deadzone;
        binding._outerDeadzone = outerDeadzone;
        binding._scale         = radius;
        commitBinding( action, InputActionValueType::Axis2D, binding );
    }

    void InputMap::bindShortcut( const hashed_string& action, Key key, uint8 modifierMask, ActionTrigger trigger, const hashed_string& layer )
    {
        if ( action.empty() || key == Key::Unknown )
            return;

        ActionBinding binding = beginBinding( action, BindingKind::Shortcut, trigger, layer );
        binding._modifierMask = modifierMask;
        binding._arrSlot[0]   = InputKey::fromKey( key );
        commitBinding( action, InputActionValueType::Boolean, binding );
    }

    void InputMap::bindAnyKey( const hashed_string& action, const hashed_string& layer )
    {
        if ( action.empty() )
            return;

        ActionBinding binding = beginBinding( action, BindingKind::AnyKey, ActionTrigger::Pressed, layer );
        commitBinding( action, InputActionValueType::Boolean, binding );
    }

    void InputMap::bindChord( const hashed_string& action, Key modifierKey, Key triggerKey, ActionTrigger trigger, const hashed_string& layer )
    {
        const bool bInvalidChordArguments = action.empty() || modifierKey == Key::Unknown || triggerKey == Key::Unknown;
        if ( bInvalidChordArguments )
            return;

        ActionBinding binding = beginBinding( action, BindingKind::Chord, trigger, layer );
        binding._arrSlot[0]   = InputKey::fromKey( modifierKey );
        binding._arrSlot[1]   = InputKey::fromKey( triggerKey );
        commitBinding( action, InputActionValueType::Boolean, binding );
    }

    Subscription InputMap::bindActionCallback( const hashed_string& action, const ActionCallbackDelegate& callback )
    {
        if ( action.empty() || callback.isBound() == false )
            return {};
        return getOrCreateAction( action )._onTriggered.add( callback );
    }

    Subscription InputMap::bindPhaseCallback( const hashed_string& action, ActionPhase phase, const ActionCallbackDelegate& callback )
    {
        if ( action.empty() || callback.isBound() == false )
            return {};
        return getOrCreateAction( action )._arrOnPhase[static_cast<size_t>( phase )].add( callback );
    }

    Subscription InputMap::bindVector2DCallback( const hashed_string& action, const Vector2DCallbackDelegate& callback )
    {
        if ( action.empty() || callback.isBound() == false )
            return {};
        return getOrCreateAction( action, InputActionValueType::Axis2D )._onVector2D.add( callback );
    }

    void InputMap::registerLayer( const hashed_string& name, int32 priority, bool bEnabled, bool bBlockLower, bool bAlwaysOn )
    {
        ensureLayer( name, priority, bEnabled, bBlockLower, bAlwaysOn );
    }

    void InputMap::setLayerEnabled( const hashed_string& layer, bool bEnabled )
    {
        LayerDef* pLayer = findLayer( layer );
        if ( pLayer != nullptr )
            pLayer->_bEnabled = bEnabled ? SW_TRUE : SW_FALSE;
    }

    Subscription InputMap::pushLayer( const hashed_string& layer, bool bBlockLower )
    {
        ensureLayer( layer, 0, false );
        // 막지 않는 칸은 막는 칸 아래에 끼운다 — 막는 칸끼리, 막지 않는 칸끼리는 넣은 순서다.
        size_t at = _listLayerStack.size();
        if ( bBlockLower == false )
        {
            while ( at > 0 && _listLayerStack[at - 1]._bBlockLower )
            {
                --at;
            }
        }
        _listLayerStack.insert( _listLayerStack.begin() + static_cast<ptrdiff_t>( at ), LayerStackEntry{ layer, ++_lastLayerRequestID, bBlockLower } );
        return _layerSubscriptions.issue( _lastLayerRequestID );
    }

    Subscription InputMap::enableLayer( const hashed_string& layer )
    {
        _listLayerEnable.push_back( LayerEnableRequest{ layer, ++_lastLayerRequestID } );
        return _layerSubscriptions.issue( _lastLayerRequestID );
    }

    void InputMap::releaseLayer( uint64 id )
    {
        // 칸이거나 켜기 요청이다 — id 를 함께 쓰므로 한쪽에만 있다.
        (void)VectorUtil::removeIf( _listLayerStack, [id]( const LayerStackEntry& entry )
        { return entry._id == id; } );
        (void)VectorUtil::removeIf( _listLayerEnable, [id]( const LayerEnableRequest& request )
        { return request._id == id; } );
    }

    bool InputMap::isLayerRequested( const LayerDef& layer ) const
    {
        if ( layer._bEnabled == SW_TRUE )
            return true;
        return VectorUtil::containsBy<&LayerStackEntry::_name>( _listLayerStack, layer._name ) || VectorUtil::containsBy<&LayerEnableRequest::_name>( _listLayerEnable, layer._name );
    }

    string_view InputMap::getCurrentTopLayer() const
    {
        if ( _listLayerStack.empty() == false )
            return _listLayerStack.back()._name.view();
        return {};
    }

    void InputMap::collectLayerStack( vector<hashed_string>& outListLayer ) const
    {
        outListLayer.clear();
        outListLayer.reserve( _listLayerStack.size() );
        for ( const LayerStackEntry& entry : _listLayerStack )
        {
            outListLayer.push_back( entry._name );
        }
    }

    void InputMap::collectLayerRequestIDs( vector<uint64>& outListRequestID ) const
    {
        outListRequestID.clear();
        outListRequestID.reserve( _listLayerStack.size() );
        for ( const LayerStackEntry& entry : _listLayerStack )
        {
            outListRequestID.push_back( entry._id );
        }
    }

    void InputMap::collectEnabledLayers( vector<hashed_string>& outListLayer ) const
    {
        outListLayer.clear();
        for ( const LayerDef& def : _def._listLayerEntry )
        {
            if ( def._bEnabled == SW_TRUE )
                outListLayer.push_back( def._name );
        }
    }

    void InputMap::enableOnlyLayer( const hashed_string& layer )
    {
        const hashed_string hLayer( layer );
        for ( auto& [name, index] : _def._mapLayer )
        {
            LayerDef& def = _def._listLayerEntry[index];
            if ( def._bAlwaysOn == SW_TRUE )
                continue;
            def._bEnabled = ( name == hLayer ) ? SW_TRUE : SW_FALSE;
        }
    }

    bool InputMap::rebindKey( const hashed_string& action, Key newKey, uint32 bindIndex )
    {
        return rebindSlot( action, InputKey::fromKey( newKey ), bindIndex );
    }

    bool InputMap::rebindSlot( const hashed_string& action, InputKey slot, uint32 bindIndex )
    {
        ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || bindIndex >= pEntry->_listBinding.size() )
            return false;

        // 종류는 그대로 두고 그 종류에서 키가 들어가는 슬롯만 바꾼다(`rebindKey` 설명 참고). 단일 키로 바꾸면 수식 키와 축이 사라진다.
        ActionBinding&         binding        = pEntry->_listBinding[bindIndex]._binding;
        const optional<uint32> foundSlotIndex = InputMapInternal::findRebindTargetSlot( action, bindIndex, binding, slot );
        if ( foundSlotIndex.has_value() == false )
            return false;
        const uint32 slotIndex = *foundSlotIndex;
        // 맵 읽기와 같은 검사 — 가상 커서가 마우스로 바꾸는 스틱 · 버튼으로는 다시 묶지 않는다(사용자 설정의 키 바인딩도 이 길이다).
        ActionBinding candidate       = binding;
        candidate._arrSlot[slotIndex] = slot;
        if ( reportVirtualCursorConflict( "rebind", action, candidate ) )
            return false;
        binding = std::move( candidate );
        reseedBindingState( *pEntry, bindIndex );
        ++_bindingRevision;
        return true;
    }

    bool InputMap::rebindKeyShortcut( const hashed_string& action, uint32 bindIndex, Key key, uint8 modifierMask )
    {
        ActionEntry* pEntry      = findAction( action );
        const bool   bValidChord = key != Key::Unknown && ( modifierMask & ~ModifierKey::All ) == 0;
        const bool   bNoBinding  = pEntry == nullptr || bindIndex >= pEntry->_listBinding.size();
        if ( bNoBinding || bValidChord == false )
            return false;
        ActionBinding& binding        = pEntry->_listBinding[bindIndex]._binding;
        const bool     bKeyboardSlot  = binding._arrSlot[0]._deviceKind == InputDeviceKind::Keyboard;
        const bool     bKeyOrShortcut = binding._kind == BindingKind::SingleSlot || binding._kind == BindingKind::Shortcut;
        if ( bKeyboardSlot == false || bKeyOrShortcut == false )
        {
            SW_LOG_WARNING_ID( "InputMap.RebindBindingNotKeyboard", "rebind: binding %# of '%#' is not a keyboard key or shortcut - a key with modifiers cannot replace it", bindIndex, action.c_str() );
            return false;
        }
        // 수정 키가 없으면 단일 키, 있으면 단축키다 — 읽기(`<bind modifier>`)와 같은 규칙이라 저장 · 다시 읽기에서 종류가 바뀌지 않는다.
        binding._kind         = modifierMask == ModifierKey::None ? BindingKind::SingleSlot : BindingKind::Shortcut;
        binding._modifierMask = modifierMask;
        binding._arrSlot[0]   = InputKey::fromKey( key );
        reseedBindingState( *pEntry, bindIndex );
        ++_bindingRevision;
        return true;
    }

    bool InputMap::swapKeyShortcut( const hashed_string& action, uint32 bindIndex, const hashed_string& otherAction, Key key, uint8 modifierMask )
    {
        const ActionBinding* pBefore = getBinding( action, bindIndex );
        if ( pBefore == nullptr )
            return false;
        const ActionBinding before         = *pBefore;
        const InputKey      keySlot        = InputKey::fromKey( key );
        uint32              otherBindIndex = 0;
        const uint32        otherCount     = getBindingCount( otherAction );
        while ( otherBindIndex < otherCount )
        {
            const ActionBinding* pOther = getBinding( otherAction, otherBindIndex );
            if ( pOther->_arrSlot[0] == keySlot && pOther->_modifierMask == modifierMask )
                break;
            ++otherBindIndex;
        }
        if ( otherBindIndex == otherCount || rebindKeyShortcut( action, bindIndex, key, modifierMask ) == false )
            return false;
        if ( rebindKeyShortcut( otherAction, otherBindIndex, static_cast<Key>( before._arrSlot[0]._controlIndex ), before._modifierMask ) )
            return true;
        (void)rebindKeyShortcut( action, bindIndex, static_cast<Key>( before._arrSlot[0]._controlIndex ), before._modifierMask ); // 방금 있던 조합이다
        return false;
    }

    bool InputMap::findSameLayerInputConflict( const hashed_string& action, uint32 bindIndex, hashed_string& outOtherAction ) const
    {
        const ActionBinding* pBinding = getBinding( action, bindIndex );
        if ( pBinding == nullptr )
            return false;
        const uint32 slotCount = BindingKinds::getConflictSlotCount( pBinding->_kind );
        if ( slotCount == 0 )
            return false;
        for ( const hashed_string& otherName : _def._listActionName )
        {
            const ActionEntry* pOther = otherName == action ? nullptr : findAction( otherName );
            if ( pOther == nullptr )
                continue;
            for ( const BindingEntry& otherEntry : pOther->_listBinding )
            {
                const ActionBinding& other      = otherEntry._binding;
                bool                 bSameInput = other._kind == pBinding->_kind && other._layer == pBinding->_layer && other._trigger == pBinding->_trigger &&
                                                  other._modifierMask == pBinding->_modifierMask;
                for ( uint32 slotIndex = 0; bSameInput && slotIndex < slotCount; ++slotIndex )
                {
                    bSameInput = other._arrSlot[slotIndex] == pBinding->_arrSlot[slotIndex];
                }
                if ( bSameInput )
                {
                    outOtherAction = otherName;
                    return true;
                }
            }
        }
        return false;
    }

    const ActionBinding* InputMap::getDefaultBinding( const hashed_string& action, uint32 bindIndex ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || bindIndex >= pEntry->_listBinding.size() )
            return nullptr;
        return &pEntry->_listBinding[bindIndex]._defaultBinding;
    }

    bool InputMap::isActionRemapped( const hashed_string& action ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr )
            return false;
        return ContainerUtil::containsIf( pEntry->_listBinding, []( const BindingEntry& entry )
        { return entry._binding.hasSameDefinition( entry._defaultBinding ) == false; } );
    }

    bool InputMap::rebindWithResolution( const hashed_string& action, InputKey newSlot, ConflictResolution strategy, uint32 bindIndex )
    {
        ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || bindIndex >= pEntry->_listBinding.size() )
            return false;

        // 대상의 어느 슬롯을 바꾸는지는 `rebindSlot` 과 같은 규칙이다(Chord 는 방아쇠, 키 하나로 못 바꾸는 종류는 거절). 늘 0 번에 쓰면
        // Chord 의 수식 키를 덮어쓰고, 겹침도 다른 액션의 0 번 슬롯만 보면 Chord 의 방아쇠나 축의 양의 키와 겹쳐도 알 수 없다.
        const ActionBinding&   target          = pEntry->_listBinding[bindIndex]._binding;
        const optional<uint32> foundTargetSlot = InputMapInternal::findRebindTargetSlot( action, bindIndex, target, newSlot );
        if ( foundTargetSlot.has_value() == false )
            return false;
        const uint32  targetSlot       = *foundTargetSlot;
        ActionBinding candidate        = target;
        candidate._arrSlot[targetSlot] = newSlot;
        if ( reportVirtualCursorConflict( "rebind", action, candidate ) )
            return false;
        ++_bindingRevision;
        const hashed_string targetLayer = target._layer;

        hashed_string    conflictingAction{};
        uint32           conflictingBindIndex = 0;
        optional<uint32> conflictingSlot{};
        // 겹치는 상대가 여럿이면 어느 것을 바꿀지가 해시 순서에 따라 달라지지 않게 저장 순서(`_listActionName`)로 훑는다.
        for ( const hashed_string& actName : _def._listActionName )
        {
            const ActionEntry* pOther = actName == action ? nullptr : findAction( actName );
            if ( pOther == nullptr )
                continue;
            for ( uint32 bIndex = 0; bIndex < pOther->_listBinding.size(); ++bIndex )
            {
                if ( pOther->_listBinding[bIndex]._binding._layer != targetLayer )
                    continue;
                conflictingSlot = InputMapInternal::findConflictingSlot( pOther->_listBinding[bIndex]._binding, newSlot );
                if ( conflictingSlot.has_value() )
                {
                    conflictingAction    = actName;
                    conflictingBindIndex = bIndex;
                    break;
                }
            }
            if ( conflictingAction.empty() == false )
                break;
        }

        if ( conflictingAction.empty() == false )
        {
            ActionEntry* pConflictEntry = findAction( conflictingAction );
            if ( strategy == ConflictResolution::Swap && pConflictEntry != nullptr )
            {
                const InputKey oldSlot  = pEntry->_listBinding[bindIndex]._binding._arrSlot[targetSlot];
                ActionBinding& conflict = pConflictEntry->_listBinding[conflictingBindIndex]._binding;
                // 맞바꿀 상대가 키보드만 받는 종류(2D 합성 · 조합 키)면 옛 슬롯이 패드 버튼일 때 그 종류가 담지 못한다.
                if ( BindingKinds::canHoldSlot( conflict._kind, oldSlot ) == false )
                {
                    SW_LOG_WARNING_ID( "InputMap.RebindSwapWrongDevice", "rebind: '%#' 의 '%#' 바인딩은 '%#' 를 담지 못해 '%#' 와 맞바꾸지 않는다", conflictingAction.c_str(),
                                       BindingKinds::toName( conflict._kind ), InputKey::toText( oldSlot ).c_str(), action.c_str() );
                    return false;
                }
                conflict._arrSlot[*conflictingSlot]                           = oldSlot;
                pEntry->_listBinding[bindIndex]._binding._arrSlot[targetSlot] = newSlot;
                reseedBindingState( *pEntry, bindIndex );
                reseedBindingState( *pConflictEntry, conflictingBindIndex );
                return true;
            }
            if ( strategy == ConflictResolution::Override && pConflictEntry != nullptr )
            {
                // 상대 바인딩을 통째로 지운다. 슬롯만 비우면 `Unknown` 이 저장되어 다음 읽기가 맵 전체를 거절한다(`removeBinding`).
                (void)removeBinding( conflictingAction, conflictingBindIndex );
                pEntry->_listBinding[bindIndex]._binding._arrSlot[targetSlot] = newSlot;
                reseedBindingState( *pEntry, bindIndex );
                return true;
            }
            if ( strategy == ConflictResolution::AddSecondary )
            {
                commitBinding( action, pEntry->_definition._valueType, candidate );
                return true;
            }
        }

        pEntry->_listBinding[bindIndex]._binding._arrSlot[targetSlot] = newSlot;
        reseedBindingState( *pEntry, bindIndex );
        return true;
    }

    bool InputMap::findRebindSlot( const hashed_string& action, uint32 bindIndex, InputKey& outSlot ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || bindIndex >= pEntry->_listBinding.size() )
            return false;
        return InputMapInternal::readRebindSlot( pEntry->_listBinding[bindIndex]._binding, outSlot );
    }

    bool InputMap::findDefaultRebindSlot( const hashed_string& action, uint32 bindIndex, InputKey& outSlot ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || bindIndex >= pEntry->_listBinding.size() )
            return false;
        return InputMapInternal::readRebindSlot( pEntry->_listBinding[bindIndex]._defaultBinding, outSlot );
    }

    hashed_string InputMap::findBindingLayer( const hashed_string& action, uint32 bindIndex ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || bindIndex >= pEntry->_listBinding.size() )
            return {};
        return pEntry->_listBinding[bindIndex]._binding._layer;
    }

    bool InputMap::hasBindingConflict( const InputKey& slot, const hashed_string& layer, string& outConflictingAction ) const
    {
        // 저장 순서로 훑어 알리는 상대가 해시 순서에 따라 바뀌지 않게 한다(`rebindWithResolution` 과 같다).
        for ( const hashed_string& actionName : _def._listActionName )
        {
            const ActionEntry* pEntry = findAction( actionName );
            if ( pEntry == nullptr )
                continue;
            for ( const BindingEntry& bindingEntry : pEntry->_listBinding )
            {
                const ActionBinding& binding = bindingEntry._binding;
                if ( canLayersFireTogether( binding._layer, layer ) == false )
                    continue;

                // 슬롯 수는 테이블에서 가져온다(새 종류가 충돌 검사에서 빠지지 않게).
                const uint32 slotCount = BindingKinds::getConflictSlotCount( binding._kind );

                for ( uint32 slotIndex = 0; slotIndex < slotCount; ++slotIndex )
                {
                    if ( binding._arrSlot[slotIndex] == slot )
                    {
                        outConflictingAction = actionName.c_str();
                        return true;
                    }
                }
            }
        }
        return false;
    }

    bool InputMap::resetActionToDefault( const hashed_string& action )
    {
        ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || pEntry->_listBinding.empty() )
            return false;

        for ( BindingEntry& bindingEntry : pEntry->_listBinding )
        {
            bindingEntry._binding = bindingEntry._defaultBinding;
        }
        rebuildBindingStates( *pEntry );
        ++_bindingRevision;
        return true;
    }

    void InputMap::resetAllBindingsToDefault()
    {
        ++_bindingRevision;
        for ( ActionEntry& entry : _def._listActionEntry )
        {
            for ( BindingEntry& bindingEntry : entry._listBinding )
            {
                bindingEntry._binding = bindingEntry._defaultBinding;
            }
            rebuildBindingStates( entry );
        }
    }

    bool InputMap::hasLayer( const hashed_string& layer ) const
    {
        return _def._mapLayer.find( layer ) != _def._mapLayer.end();
    }

    bool InputMap::canLayersFireTogether( const hashed_string& layerA, const hashed_string& layerB ) const
    {
        return layerA == layerB || ( isLayerEnabled( layerA ) && isLayerEnabled( layerB ) );
    }

    InputMapVirtualCursor InputMap::getVirtualCursorStick() const
    {
        if ( _def._virtualCursorStick != InputMapVirtualCursor::Off )
            return _def._virtualCursorStick;
        for ( const LayerDef& def : _def._listLayerEntry )
        {
            if ( def._virtualCursor != InputMapVirtualCursor::Off && isLayerEnabled( def._name ) )
                return def._virtualCursor;
        }
        return InputMapVirtualCursor::Off;
    }

    InputMapVirtualCursor InputMap::findConflictingVirtualCursor( const hashed_string& layer ) const
    {
        if ( _def._virtualCursorStick != InputMapVirtualCursor::Off )
            return _def._virtualCursorStick;
        for ( const LayerDef& def : _def._listLayerEntry )
        {
            if ( def._virtualCursor != InputMapVirtualCursor::Off && canLayersFireTogether( def._name, layer ) )
                return def._virtualCursor;
        }
        return InputMapVirtualCursor::Off;
    }

    optional<uint32> InputMap::findActionSourceIndex( const hashed_string& action ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr )
            return nullopt;
        return pEntry->_definition._sourceIndex;
    }

    bool InputMap::isActionOverride( const hashed_string& action ) const
    {
        const ActionEntry* pEntry = findAction( action );
        return pEntry != nullptr && pEntry->_definition._bOverride == SW_TRUE;
    }

    int32 InputMap::getLayerPriority( const hashed_string& layer ) const
    {
        const LayerDef* pLayer = findLayer( layer );
        return pLayer != nullptr ? pLayer->_priority : 0;
    }

    bool InputMap::hasAction( const hashed_string& action ) const
    {
        return _def._mapAction.find( action ) != _def._mapAction.end();
    }

    bool InputMap::hasAllActions( std::initializer_list<const hashed_string*> listAction, string_view ownerName ) const
    {
        bool bAll = true;
        for ( const hashed_string* pAction : listAction )
        {
            bAll = hasActionChecked( *pAction, ownerName ) && bAll;
        }
        return bAll;
    }

    bool InputMap::hasAllActions( const vector<hashed_string>& listAction, size_t expectedCount, string_view ownerName ) const
    {
        bool bAll = true;
        if ( listAction.size() != expectedCount )
        {
            SW_LOG_ERROR_ID( "InputActionCheck.NeedsInputActionsList", "%#: needs %# input actions in the list, has %#", ownerName, static_cast<uint32>( expectedCount ), static_cast<uint32>( listAction.size() ) );
            bAll = false;
        }
        for ( const hashed_string& action : listAction )
        {
            bAll = hasActionChecked( action, ownerName ) && bAll;
        }
        return bAll;
    }

    bool InputMap::hasActionChecked( const hashed_string& action, string_view ownerName ) const
    {
        if ( action.empty() )
        {
            SW_LOG_ERROR_ID( "InputActionCheck.InputActionPROPERTYEmpty", "%#: an input action PROPERTY is empty - set it in the scene", ownerName );
            return false;
        }
        if ( hasAction( action ) == false )
        {
            SW_LOG_ERROR_ID( "InputActionCheck.InputActionNotInput", "%#: input action '%#' is not in the input map", ownerName, action.c_str() );
            return false;
        }
        return true;
    }

    ActionTrigger InputMap::getBindingTrigger( const hashed_string& action, uint32 bindIndex ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || bindIndex >= pEntry->_listBinding.size() )
            return ActionTrigger::Pressed;
        return pEntry->_listBinding[bindIndex]._binding._trigger;
    }

    template <class TEdit>
    bool InputMap::editBinding( const hashed_string& action, uint32 bindIndex, TEdit&& edit )
    {
        ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || bindIndex >= pEntry->_listBinding.size() )
            return false;
        edit( pEntry->_listBinding[bindIndex]._binding );
        edit( pEntry->_listBinding[bindIndex]._defaultBinding );
        reseedBindingState( *pEntry, bindIndex );
        ++_bindingRevision;
        return true;
    }

    bool InputMap::setBindingTrigger( const hashed_string& action, uint32 bindIndex, ActionTrigger trigger )
    {
        if ( trigger >= ActionTrigger::Count )
            return false;
        return editBinding( action, bindIndex, [trigger]( ActionBinding& binding )
        { binding._trigger = trigger; } );
    }

    bool InputMap::setBindingTriggerTime( const hashed_string& action, uint32 bindIndex, Duration time )
    {
        const Duration triggerSeconds = ( time > Duration{} ) ? time : Duration{};
        return editBinding( action, bindIndex, [triggerSeconds]( ActionBinding& binding )
        { binding._triggerTime = triggerSeconds; } );
    }

    bool InputMap::setBindingNegate( const hashed_string& action, uint32 bindIndex, bool bNegate )
    {
        return editBinding( action, bindIndex, [bNegate]( ActionBinding& binding )
        { binding._bNegate = bNegate; } );
    }

    bool InputMap::setBindingTapCount( const hashed_string& action, uint32 bindIndex, uint8 tapCount )
    {
        const uint8 clampedCount = ( tapCount < 2 ) ? static_cast<uint8>( 2 ) : tapCount;
        return editBinding( action, bindIndex, [clampedCount]( ActionBinding& binding )
        { binding._tapCount = clampedCount; } );
    }

    bool InputMap::setBindingLayer( const hashed_string& action, uint32 bindIndex, const hashed_string& layer )
    {
        const auto itLayer = _def._mapLayer.find( layer );
        if ( itLayer == _def._mapLayer.end() )
            return false;
        const uint32 layerIndex = itLayer->second;
        return editBinding( action, bindIndex, [&layer, layerIndex]( ActionBinding& binding )
        {
            binding._layer            = layer;
            binding._cachedLayerIndex = layerIndex;
        } );
    }

    bool InputMap::removeBinding( const hashed_string& action, uint32 bindIndex )
    {
        ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || bindIndex >= pEntry->_listBinding.size() )
            return false;
        VectorUtil::removeAt( pEntry->_listBinding, static_cast<size_t>( bindIndex ) );
        ++_bindingRevision;
        return true;
    }

    bool InputMap::removeAction( const hashed_string& action )
    {
        const auto it = _def._mapAction.find( action );
        if ( it == _def._mapAction.end() )
            return false;
        ActionEntry& entry = _def._listActionEntry[it->second];
        // 덮은 액션을 지우면 앞 파일의 정의가 다시 읽힌다 — 저장이 덮던 파일에 지우기로 남긴다. 앞 파일에는 원래 정의가 남아 있다(`_listShadowed`).
        if ( entry._definition._bOverride == SW_TRUE && entry._definition._sourceIndex < _def._listSource.size() )
            _def._listSource[entry._definition._sourceIndex]._listRemove.push_back( action );
        entry._listBinding.clear();
        entry._definition._bOverride = SW_FALSE;
        entry._generation            = ++_nextGeneration;
        ++_bindingRevision; // 바인딩을 비웠다 — 번호로 캐시한 쪽(충돌 표 · UI 글리프)이 다시 읽는다
        _def._mapAction.erase( it );
        (void)VectorUtil::removeSingle( _def._listActionName, action ); // 목록 순서가 저장 순서라 순서를 지키며 지운다
        return true;
    }

    uint32 InputMap::getBindingCount( const hashed_string& action ) const
    {
        const ActionEntry* pEntry = findAction( action );
        return pEntry != nullptr ? static_cast<uint32>( pEntry->_listBinding.size() ) : 0;
    }

    const ActionBinding* InputMap::getBinding( const hashed_string& action, uint32 bindIndex ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || bindIndex >= pEntry->_listBinding.size() )
            return nullptr;
        return &pEntry->_listBinding[bindIndex]._binding;
    }

    const ActionBinding* InputMap::findFirstBinding( const hashed_string& action, bool ( ActionBinding::*pAccept )() const, optional<InputDeviceKind> device ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr )
            return nullptr;
        for ( const BindingEntry& entry : pEntry->_listBinding )
        {
            const bool bDeviceMatches = device.has_value() == false || entry._binding.getDeviceKind() == *device;
            if ( ( entry._binding.*pAccept )() && bDeviceMatches )
                return &entry._binding;
        }
        return nullptr;
    }

    void InputMap::collectBindings( const ActionEntry& entry, vector<ActionBinding>& outListBinding )
    {
        outListBinding.clear();
        outListBinding.reserve( entry._listBinding.size() );
        for ( const BindingEntry& bindingEntry : entry._listBinding )
        {
            outListBinding.push_back( bindingEntry._binding );
        }
    }

    uint32 InputMap::applyUserBindings( const InputMap& source, string_view sourceName )
    {
        uint32                skippedCount = 0;
        vector<ActionBinding> listCandidate;
        for ( const hashed_string& action : source._def._listActionName )
        {
            const ActionEntry* pRead  = source.findAction( action );
            ActionEntry*       pEntry = findAction( action );
            // 바인딩 번호로 기본 바인딩과 짝지으므로 수가 같아야 한다. 에셋에서 바인딩을 더하거나 지웠으면 그 액션의 재배치는 낡았다.
            const bool bSameShape = pRead != nullptr && pEntry != nullptr && pEntry->_definition._valueType == pRead->_definition._valueType &&
                                    pEntry->_listBinding.size() == pRead->_listBinding.size();
            if ( bSameShape == false )
            {
                SW_LOG_WARNING_ID( "InputMap.UserBindingsStale", "사용자 바인딩 '%#': 액션 '%#' 이 맵에 없거나 값 종류 · 바인딩 수가 다르다 - 그 액션은 기본 바인딩으로 둔다", sourceName,
                                   action.c_str() );
                ++skippedCount;
                continue;
            }
            collectBindings( *pRead, listCandidate );
            bool bUsable = true;
            for ( ActionBinding& candidate : listCandidate )
            {
                // 레이어 번호는 읽은 쪽 맵의 것이다. 이 맵의 번호로 다시 정한다.
                const auto itLayer = _def._mapLayer.find( candidate._layer );
                if ( itLayer == _def._mapLayer.end() )
                {
                    SW_LOG_WARNING_ID( "InputMap.UserBindingsUnknownLayer", "사용자 바인딩 '%#': 액션 '%#' 이 맵에 없는 레이어 '%#' 를 적었다 - 그 액션은 기본 바인딩으로 둔다", sourceName,
                                       action.c_str(), candidate._layer.c_str() );
                    bUsable = false;
                    break;
                }
                candidate._cachedLayerIndex = itLayer->second;
                if ( reportVirtualCursorConflict( sourceName, action, candidate ) )
                {
                    bUsable = false;
                    break;
                }
            }
            if ( bUsable == false )
            {
                ++skippedCount;
                continue;
            }
            for ( size_t bindIndex = 0; bindIndex < listCandidate.size(); ++bindIndex )
            {
                pEntry->_listBinding[bindIndex]._binding = listCandidate[bindIndex];
            }
            rebuildBindingStates( *pEntry );
            ++_bindingRevision;
        }
        return skippedCount;
    }

    void InputMap::ensureActionListed( const hashed_string& action )
    {
        VectorUtil::addUnique( _def._listActionName, action );
    }

    LayerDef& InputMap::ensureLayer( const hashed_string& name, int32 priority, bool bEnabled, bool bBlockLower, bool bAlwaysOn )
    {
        auto it = _def._mapLayer.find( name );
        if ( it != _def._mapLayer.end() )
            return _def._listLayerEntry[it->second];

        LayerDef def{};
        def._name        = name;
        def._priority    = priority;
        def._bEnabled    = bEnabled ? SW_TRUE : SW_FALSE;
        def._bBlockLower = bBlockLower ? SW_TRUE : SW_FALSE;
        def._bAlwaysOn   = bAlwaysOn ? SW_TRUE : SW_FALSE;
        def._sourceIndex = _def._currentSourceIndex;

        _def._listLayerName.push_back( def._name );
        const uint32 index = static_cast<uint32>( _def._listLayerEntry.size() );
        _def._listLayerEntry.push_back( def );
        _def._mapLayer.emplace( name, index );
        return _def._listLayerEntry[index];
    }

    InputMap::ActionEntry& InputMap::getOrCreateAction( const hashed_string& action, InputActionValueType valueType )
    {
        ensureActionListed( action );
        auto it = _def._mapAction.find( action );
        if ( it == _def._mapAction.end() )
        {
            const uint32 index = static_cast<uint32>( _def._listActionEntry.size() );

            ActionEntry entry{};
            entry._definition._valueType   = valueType;
            entry._handleIndex             = index;
            entry._generation              = ++_nextGeneration;
            entry._definition._sourceIndex = _def._currentSourceIndex;
            _def._listActionEntry.push_back( std::move( entry ) );
            _def._mapAction.emplace( action, index );
            return _def._listActionEntry[index];
        }

        ActionEntry& entry = _def._listActionEntry[it->second];
        if ( entry._definition._valueType == InputActionValueType::Boolean && valueType != InputActionValueType::Boolean )
            entry._definition._valueType = valueType;
        return entry;
    }

    LayerDef* InputMap::findLayer( const hashed_string& name )
    {
        auto it = _def._mapLayer.find( name );
        return it != _def._mapLayer.end() ? &_def._listLayerEntry[it->second] : nullptr;
    }

    const LayerDef* InputMap::findLayer( const hashed_string& name ) const
    {
        auto it = _def._mapLayer.find( name );
        return it != _def._mapLayer.end() ? &_def._listLayerEntry[it->second] : nullptr;
    }

    InputMap::ActionEntry* InputMap::findAction( const hashed_string& action )
    {
        auto it = _def._mapAction.find( action );
        return it != _def._mapAction.end() ? &_def._listActionEntry[it->second] : nullptr;
    }

    const InputMap::ActionEntry* InputMap::findAction( const hashed_string& action ) const
    {
        auto it = _def._mapAction.find( action );
        return it != _def._mapAction.end() ? &_def._listActionEntry[it->second] : nullptr;
    }

    // ------------------------------------------------------------------------------
    // XML 정의 · 묶음의 로드와 저장
    // ------------------------------------------------------------------------------
    bool InputMap::loadFromAsset( const AssetID& assetID )
    {
        return loadDefinition( assetID, false, true );
    }

    bool InputMap::appendFromAsset( const AssetID& assetID )
    {
        return loadDefinition( assetID, true, true );
    }

    bool InputMap::loadSources( const vector<AssetID>& listAsset )
    {
        if ( listAsset.empty() )
        {
            InputMapInternal::logEmptySourceList();
            clear();
            return false;
        }
        // 같은 묶음이고 읽은 파일이 그대로면 지난번 정의를 베낀다 — 파일 읽기 · 파싱 · 겹침 검사(바인딩 수의 제곱)를 다시 하지 않는다.
        const CacheStatsHandle stats           = CacheStats::getOrCreate( kSourceListCacheName );
        const bool             bSameSourceList = _pLoadedSourceList != nullptr && _pLoadedSourceList->_listAsset == listAsset;
        if ( bSameSourceList && _pLoadedSourceList->_digest.isCurrent() )
        {
            stats.recordHit();
            AssetReadTrace::replay( _pLoadedSourceList->_digest ); // 바깥 기록은 이 맵이 기댄 파일을 그대로 안다
            _def = _pLoadedSourceList->_def.cloneWithoutCallbacks();
            for ( ActionEntry& entry : _def._listActionEntry )
            {
                entry._generation = ++_nextGeneration; // 새로 읽을 때와 같다 — 앞 정의의 액션 핸들이 살아나지 않는다
                rebuildBindingStates( entry );         // 눌림의 첫 상태는 지금 장치로 다시 잡는다(`commitBinding` — 읽어 둔 때의 눌림을 들고 오지 않는다)
            }
            resetFrameState();
            return true;
        }
        stats.recordMiss();
        AssetReadTrace trace;
        bool           bValid = true;
        for ( size_t index = 0; index < listAsset.size() && bValid; ++index )
        {
            bValid = loadDefinition( listAsset[index], index > 0, false );
        }
        if ( finishSources( bValid, listAsset.back().view() ) == false )
            return false;
        const shared_ptr<LoadedSourceList> pLoaded = make_shared<LoadedSourceList>();
        pLoaded->_listAsset                        = listAsset;
        pLoaded->_digest                           = trace.makeDigest();
        pLoaded->_def                              = _def.cloneWithoutCallbacks();
        _pLoadedSourceList                         = pLoaded;
        return true;
    }

    InputMap::MapDef InputMap::MapDef::cloneWithoutCallbacks() const
    {
        MapDef clone;
        clone._mapAction = _mapAction;
        clone._mapLayer  = _mapLayer;
        for ( const ActionEntry& source : _listActionEntry )
        {
            ActionEntry entry;
            entry._definition  = source._definition;
            entry._listBinding = source._listBinding;
            entry._handleIndex = source._handleIndex;
            entry._generation  = source._generation;
            clone._listActionEntry.push_back( std::move( entry ) );
        }
        clone._listLayerEntry     = _listLayerEntry;
        clone._listActionName     = _listActionName;
        clone._listLayerName      = _listLayerName;
        clone._listSource         = _listSource;
        clone._currentSourceIndex = _currentSourceIndex;
        clone._virtualCursorStick = _virtualCursorStick;
        return clone;
    }

    bool InputMap::loadSourceTexts( const vector<InputMapSourceText>& listSource )
    {
        if ( listSource.empty() )
        {
            InputMapInternal::logEmptySourceList();
            clear();
            return false;
        }
        bool bValid = true;
        for ( size_t index = 0; index < listSource.size() && bValid; ++index )
        {
            const InputMapSourceText& source = listSource[index];
            XMLDocument               doc;
            bValid = doc.parse( source._text, source._assetPath ) && loadDefinitionDocument( doc, source._assetPath, source._assetPath, index > 0, false );
        }
        return finishSources( bValid, listSource.back()._assetPath );
    }

    bool InputMap::finishSources( bool bValid, string_view sourceName )
    {
        // 뒤 파일의 `virtualCursor` 는 앞 파일의 바인딩과도 겹칠 수 있고, 앞 파일끼리의 겹침은 뒤 파일이 풀 수 있다 — 검사는 다 읽은 맵에 한 번 한다.
        if ( bValid )
            bValid = countVirtualCursorConflicts( sourceName ) == 0 && countAllSameLayerInputConflicts( sourceName ) == 0 && countUnknownHoldActions( sourceName ) == 0;
        if ( bValid == false )
        {
            SW_LOG_ERROR_ID( "InputMap.BundleRejected", "InputMap: the bundle ending in %# was rejected (listed above) - no actions are bound", sourceName );
            clear();
        }
        return bValid;
    }

    uint32 InputMap::countUnknownHoldActions( string_view sourceName ) const
    {
        uint32 count = 0;
        for ( const hashed_string& actionName : _def._listActionName )
        {
            const ActionEntry* pEntry = findAction( actionName );
            if ( pEntry == nullptr )
                continue;
            for ( const BindingEntry& entry : pEntry->_listBinding )
            {
                const hashed_string& holdAction = entry._binding._holdAction;
                if ( holdAction.empty() || findAction( holdAction ) != nullptr )
                    continue;
                SW_LOG_ERROR_ID( "InputMap.HoldActionUnknown", "InputMap %#: 액션 '%#' 의 hold 액션 '%#' 이 없습니다", sourceName, actionName.c_str(), holdAction.c_str() );
                ++count;
            }
        }
        return count;
    }

    bool InputMap::loadFromDetachedText( string_view xmlText, string_view sourceAssetPath )
    {
        XMLDocument doc;
        if ( doc.parse( xmlText, sourceAssetPath ) == false )
        {
            SW_LOG_WARNING_ID( "InputMap.FailedLoadInputMap", "Failed to load InputMap %#", sourceAssetPath );
            return false;
        }
        return loadDefinitionDocument( doc, sourceAssetPath, sourceAssetPath, false, true );
    }

    bool InputMap::loadDefinition( const AssetID& assetID, bool bAppend, bool bCheckConflicts )
    {
        const string_view relativePath = assetID.view();
        XMLDocument       doc;
        AssetReadOrigin   origin;
        if ( doc.loadAsset( assetID, &origin ) == false )
        {
            SW_LOG_WARNING_ID( "InputMap.FailedLoadInputMap", "Failed to load InputMap %#", relativePath );
            return false;
        }
        return loadDefinitionDocument( doc, relativePath, origin.toString(), bAppend, bCheckConflicts );
    }

    bool InputMap::loadDefinitionDocument( const XMLDocument& doc, string_view relativePath, string_view absPath, bool bAppend, bool bCheckConflicts )
    {
        XMLNode root = doc.getRoot( "InputMap" );
        if ( root.isValid() == false )
        {
            SW_LOG_WARNING_ID( "InputMap.MissingInputMap", "Missing <InputMap> in %#", absPath );
            return false;
        }
        if ( bAppend )
            return readDefinitionRoot( root, relativePath, absPath, true, bCheckConflicts );

        // 첫 파일은 빈 정의에 읽고, 실패하면 쓰던 정의를 돌려놓는다(언리얼 재가져오기가 실패하면 옛 에셋을 두는 꼴).
        // StagedRead::into 대신 옮겨 두기를 쓰는 까닭: 읽기 도우미(ensureLayer · commitBinding)가 이 맵의 `_def` 와 장치 상태를 함께 본다.
        // 옮기기는 액션 칸의 콜백 구독을 함께 데려가므로 돌려놓은 맵의 콜백이 그대로 산다.
        MapDef previous = std::move( _def );
        _def            = MapDef{};
        if ( readDefinitionRoot( root, relativePath, absPath, false, bCheckConflicts ) == false )
        {
            _def = std::move( previous );
            return false;
        }
        resetFrameState();
        return true;
    }

    bool InputMap::readDefinitionRoot( const XMLNode& root, string_view relativePath, string_view absPath, bool bAppend, bool bCheckConflicts )
    {
        // 읽기 단계: 맵 전체 값 → 레이어 → 액션 → 충돌 검사. 단계가 실패하면 거기서 끝낸다.
        // 맵 값 · 레이어 · 액션 읽기의 판정은 문맥 하나에 적고 셋을 읽은 자리에서 낸다.
        ValidationContext context( absPath );
        bool              bVirtualCursorWritten = false;
        if ( readMapSettings( root, context, bVirtualCursorWritten ) == false )
        {
            (void)context.report();
            return false;
        }
        // 이 파일의 레이어 · 액션이 이 번호를 받는다.
        _def._listSource.emplace_back( relativePath, bVirtualCursorWritten );
        _def._currentSourceIndex = static_cast<uint32>( _def._listSource.size() - 1 );

        bool bValid = true;
        readLayerDefinitions( root, context, bAppend, bValid );
        vector<hashed_string> listLoadedAction;
        readActionDefinitions( root, context, bAppend, listLoadedAction, bValid );
        (void)context.report();

        if ( bValid == false )
        {
            SW_LOG_ERROR_ID( "InputMap.InputMapInvalidAttributeValues", "InputMap %# has invalid attribute values (listed above)", absPath );
            return false;
        }
        if ( bCheckConflicts == false )
            return true;
        // 가상 커서가 마우스로 바꾸는 스틱 · 버튼을 액션에 따로 묶으면 한 입력이 두 입력이 된다 — 읽기를 실패로 돌려 데이터를 고치게 한다.
        if ( countVirtualCursorConflicts( absPath ) > 0 )
            return false;
        uint32 sameLayerConflictCount = 0;
        for ( const hashed_string& actionName : listLoadedAction )
        {
            sameLayerConflictCount += countSameLayerInputConflicts( absPath, actionName );
        }
        return sameLayerConflictCount == 0;
    }

    bool InputMap::readMapSettings( const XMLNode& root, ValidationContext& context, bool& outbVirtualCursorWritten )
    {
        static constexpr const utf8* kArrRootChild[] = { "layers", "layer", "action", "override", "remove" };
        PropertyWrittenSet           written;
        auto [params, bProperties] = XMLFields::readProperties<InputMapRootParams>( root, context, written );
        const bool bChildren       = root.reportUnknownChildren( kArrRootChild, context );
        if ( bProperties == false || bChildren == false )
            return false;
        outbVirtualCursorWritten = written.isWritten( params, params._virtualCursor );
        if ( params._virtualCursor == InputMapVirtualCursor::Off )
            return true;
        // 묶음의 첫 파일은 빈 정의에 읽으므로 앞 값이 없다. 두 파일이 적으면 이기는 값이 읽는 차례로 정해지므로 거절한다.
        if ( _def._virtualCursorStick != InputMapVirtualCursor::Off )
        {
            context.addError( "InputMap.VirtualCursorSetTwice", "sets virtualCursor but an earlier map of the bundle already did" );
            return false;
        }
        _def._virtualCursorStick = params._virtualCursor;
        return true;
    }

    bool InputMap::readLayer( const XMLNode& layerNode, ValidationContext& context, bool bAppend, const utf8* pChildName, hashed_string& outName )
    {
        auto [params, bProperties] = XMLFields::readProperties<InputMapLayerParams>( layerNode, context );
        const bool bChildren       = layerNode.reportUnknownChildren( &pChildName, pChildName != nullptr ? 1u : 0u, context );
        if ( bProperties == false || bChildren == false )
            return false;
        outName                   = params._name;
        const bool bLayerRepeated = bAppend && hasLayer( params._name );
        if ( bLayerRepeated && pChildName == nullptr )
        {
            context.addError( "InputMap.InputMapRedefinesLayerMap", "redefines layer '%#' that the map already has - put actions in it with <layer name=...> instead", params._name.c_str() );
            return false;
        }
        if ( hasLayer( params._name ) == false || pChildName == nullptr )
            ensureLayer( params._name, params._priority, params._bEnabled, params._bBlockLower, params._bAlwaysOn )._virtualCursor = params._virtualCursor;
        return true;
    }

    void InputMap::readLayerDefinitions( const XMLNode& root, ValidationContext& context, bool bAppend, bool& inoutbValid )
    {
        static constexpr const utf8* kArrLayersChild[] = { "layer" };
        const XMLNode                layersNode        = root.findChild( "layers" );
        inoutbValid                                    = layersNode.reportUnknownChildren( kArrLayersChild, context ) && inoutbValid;
        for ( const XMLNode layerNode : layersNode.children( "layer" ) )
        {
            hashed_string name;
            inoutbValid = readLayer( layerNode, context, bAppend, nullptr, name ) && inoutbValid;
        }
    }

    void InputMap::readActionDefinitions( const XMLNode& root, ValidationContext& context, bool bAppend, vector<hashed_string>& outListLoadedAction, bool& inoutbValid )
    {
        // 더할 때는 이미 있는 액션을 다시 정의하지 못한다(두 파일이 같은 이름을 쓰면 바인딩이 섞인다). 더한 액션은 끝에서 같은 레이어 충돌을 본다.
        const auto loadAction = [&]( const XMLNode& actionNode, const hashed_string& inheritedLayer )
        {
            // 머리 칸을 먼저 읽어 이름으로 판정한다 — 바인딩은 그 뒤에 더한다.
            InputMapActionParams params;
            if ( InputMapXML::tryReadActionParams( actionNode, context, params, inoutbValid ) == false )
                return;
            const hashed_string& actionName = params._name;
            if ( bAppend && actionName.empty() == false )
            {
                if ( hasAction( actionName ) )
                {
                    context.addError( "InputMap.InputMapDefinesActionMap", "defines action '%#' that the map already has", actionName.c_str() );
                    inoutbValid = false;
                    return;
                }
                outListLoadedAction.push_back( actionName );
            }
            InputMapXML::readActionBindings( *this, actionNode, params, inheritedLayer, context, inoutbValid );
        };

        for ( const XMLNode layerNode : root.children( "layer" ) )
        {
            hashed_string layerName;
            if ( readLayer( layerNode, context, bAppend, "action", layerName ) == false )
            {
                inoutbValid = false;
                continue;
            }
            for ( const XMLNode actionNode : layerNode.children( "action" ) )
            {
                loadAction( actionNode, layerName );
            }
        }

        // 묶음 밖의 액션은 물려받을 레이어가 없다 — 액션이나 바인딩이 `layer` 를 적는다(`InputMapXML::readAction`).
        for ( const XMLNode actionNode : root.children( "action" ) )
        {
            loadAction( actionNode, hashed_string{} );
        }

        // 차이는 앞 파일이 있어야 뜻이 있다. 묶음의 첫 파일(또는 홀로 읽는 맵)에 적은 것은 틀린 파일이다.
        const bool bHasDeltaElement = root.findChild( "override" ).isValid() || root.findChild( "remove" ).isValid();
        if ( bAppend == false && bHasDeltaElement )
        {
            context.addError( "InputMap.DiffWithoutEarlierMap", "has <override> or <remove> but no earlier map of the bundle - only a later map of a bundle can" );
            inoutbValid = false;
            return;
        }
        for ( const XMLNode node : root.children( "override" ) )
        {
            readOverride( node, context, outListLoadedAction, inoutbValid );
        }
        for ( const XMLNode node : root.children( "remove" ) )
        {
            readRemove( node, context, inoutbValid );
        }
    }

    InputMap::ActionEntry* InputMap::findDiffTarget( const XMLNode& node, const hashed_string& action, ValidationContext& context )
    {
        ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr )
        {
            context.addError( "InputMap.DiffUnknownAction", "<%#> names action '%#' that no earlier map of the bundle defines", node.getName(), action.c_str() );
            return nullptr;
        }
        if ( pEntry->_definition._bOverride == SW_TRUE )
        {
            context.addError( "InputMap.DiffTwice", "<%#> names action '%#' that %# already overrode - one diff per action, or the winner depends on the load order", node.getName(),
                              action.c_str(), _def._listSource[pEntry->_definition._sourceIndex]._assetPath.c_str() );
            return nullptr;
        }
        if ( pEntry->_definition._sourceIndex == _def._currentSourceIndex )
        {
            context.addError( "InputMap.DiffSameFile", "<%#> names action '%#' that the same file defines - edit the definition instead", node.getName(), action.c_str() );
            return nullptr;
        }
        return pEntry;
    }

    void InputMap::shadowActionDefinition( const ActionEntry& entry, const hashed_string& action )
    {
        SourceActionSnapshot snapshot;
        snapshot._action    = action;
        snapshot._valueType = entry._definition._valueType;
        collectBindings( entry, snapshot._listBinding );
        _def._listSource[entry._definition._sourceIndex]._listShadowed.push_back( std::move( snapshot ) );
    }

    void InputMap::readOverride( const XMLNode& node, ValidationContext& context, vector<hashed_string>& outListLoadedAction, bool& inoutbValid )
    {
        // 머리 칸을 먼저 읽어 덮을 대상을 이름으로 찾는다 — 바인딩은 그 뒤에 더한다.
        InputMapActionParams params;
        if ( InputMapXML::tryReadActionParams( node, context, params, inoutbValid ) == false )
            return;
        const hashed_string action = params._name;
        ActionEntry* const  pEntry = findDiffTarget( node, action, context );
        if ( pEntry == nullptr )
        {
            inoutbValid = false;
            return;
        }
        shadowActionDefinition( *pEntry, action );
        // `layer` 를 적지 않은 덮기는 덮는 액션의 레이어에 남는다 — 차이는 키만 적으면 된다.
        const hashed_string inheritedLayer = pEntry->_listBinding.empty() ? hashed_string{} : pEntry->_listBinding.front()._binding._layer;
        pEntry->_listBinding.clear();
        pEntry->_definition._sourceIndex = _def._currentSourceIndex;
        pEntry->_definition._bOverride   = SW_TRUE;
        outListLoadedAction.push_back( action );
        InputMapXML::readActionBindings( *this, node, params, inheritedLayer, context, inoutbValid );
    }

    void InputMap::readRemove( const XMLNode& node, ValidationContext& context, bool& inoutbValid )
    {
        auto [params, bProperties] = XMLFields::readProperties<InputMapRemoveParams>( node, context );
        const bool bChildren       = node.reportUnknownChildren( nullptr, 0, context );
        if ( bProperties == false || bChildren == false )
        {
            inoutbValid = false;
            return;
        }
        ActionEntry* const pEntry = findDiffTarget( node, params._name, context );
        if ( pEntry == nullptr )
        {
            inoutbValid = false;
            return;
        }
        shadowActionDefinition( *pEntry, params._name );
        (void)removeAction( params._name ); // 바로 위에서 찾았다
        _def._listSource[_def._currentSourceIndex]._listRemove.push_back( params._name );
    }

    uint32 InputMap::countAllSameLayerInputConflicts( string_view sourceName ) const
    {
        uint32                conflictCount = 0;
        vector<hashed_string> listVisited;
        for ( const hashed_string& action : _def._listActionName )
        {
            const uint32 bindCount = getBindingCount( action );
            for ( uint32 bindIndex = 0; bindIndex < bindCount; ++bindIndex )
            {
                hashed_string other{};
                if ( findSameLayerInputConflict( action, bindIndex, other ) == false || VectorUtil::contains( listVisited, other ) )
                    continue; // 짝의 앞쪽에서 이미 알렸다
                InputMapInternal::logSameLayerConflict( sourceName, action, other, findBindingLayer( action, bindIndex ) );
                ++conflictCount;
            }
            listVisited.push_back( action );
        }
        return conflictCount;
    }

    uint32 InputMap::countSameLayerInputConflicts( string_view sourceName, const hashed_string& action ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr )
            return 0;
        uint32 conflictCount = 0;
        for ( uint32 bindIndex = 0; bindIndex < static_cast<uint32>( pEntry->_listBinding.size() ); ++bindIndex )
        {
            hashed_string otherName{};
            if ( findSameLayerInputConflict( action, bindIndex, otherName ) == false )
                continue;
            InputMapInternal::logSameLayerConflict( sourceName, action, otherName, pEntry->_listBinding[bindIndex]._binding._layer );
            ++conflictCount;
        }
        return conflictCount;
    }

    uint32 InputMap::countVirtualCursorConflicts( string_view sourceName ) const
    {
        uint32 conflictCount = 0;
        for ( const hashed_string& actionName : _def._listActionName )
        {
            const ActionEntry* pEntry = findAction( actionName );
            if ( pEntry == nullptr )
                continue;
            for ( const BindingEntry& bindingEntry : pEntry->_listBinding )
            {
                if ( reportVirtualCursorConflict( sourceName, actionName, bindingEntry._binding ) )
                    ++conflictCount;
            }
        }
        return conflictCount;
    }

    bool InputMap::reportVirtualCursorConflict( string_view sourceName, const hashed_string& action, const ActionBinding& binding ) const
    {
        return reportCursorBinding( findConflictingVirtualCursor( binding._layer ), sourceName, action, binding );
    }

    bool InputMap::canStackLayers( const vector<hashed_string>& listLayer, string_view sourceName ) const
    {
        InputMapVirtualCursor cursor = InputMapVirtualCursor::Off;
        for ( const hashed_string& layer : listLayer )
        {
            const LayerDef* pLayer = findLayer( layer );
            if ( pLayer != nullptr && pLayer->_virtualCursor != InputMapVirtualCursor::Off )
                cursor = pLayer->_virtualCursor;
        }
        uint32 conflictCount = 0;
        for ( const hashed_string& actionName : _def._listActionName )
        {
            const ActionEntry* pEntry = findAction( actionName );
            if ( pEntry == nullptr )
                continue;
            for ( const BindingEntry& bindingEntry : pEntry->_listBinding )
            {
                const ActionBinding& binding = bindingEntry._binding;
                const LayerDef*      pLayer  = findLayer( binding._layer );
                const bool           bFires  = VectorUtil::contains( listLayer, binding._layer ) || ( pLayer != nullptr && pLayer->_bAlwaysOn == SW_TRUE );
                if ( bFires && reportCursorBinding( cursor, sourceName, actionName, binding ) )
                    ++conflictCount;
            }
        }
        return conflictCount == 0;
    }

    bool InputMap::reportCursorBinding( InputMapVirtualCursor virtualCursor, string_view sourceName, const hashed_string& action, const ActionBinding& binding )
    {
        if ( virtualCursor == InputMapVirtualCursor::Off )
            return false;
        using Cursor                         = VirtualCursorSettings;
        const GamepadStick cursorStick       = virtualCursor == InputMapVirtualCursor::RightStick ? GamepadStick::Right : GamepadStick::Left;
        const InputKey     arrCursorButton[] = { InputKey::fromGamepadButton( Cursor::kPrimaryButton, Cursor::kPadIndex ),
                                                 InputKey::fromGamepadButton( Cursor::kSecondaryButton, Cursor::kPadIndex ) };
        const bool         bCursorStick      = binding._kind == BindingKind::GamepadStick2D && binding._stick == cursorStick && binding._deviceIndex == Cursor::kPadIndex;
        bool               bCursorButton     = false;
        for ( const InputKey& slot : binding._arrSlot )
        {
            for ( const InputKey& button : arrCursorButton )
            {
                bCursorButton = bCursorButton || slot == button;
            }
        }
        if ( bCursorStick == false && bCursorButton == false )
            return false;
        SW_LOG_ERROR_ID( "InputMap.InputMapActionBindsVirtual", "InputMap %#: action '%#' binds the %# the virtual cursor (%#) turns into the mouse - one press would fire twice; bind the mouse only",
                         sourceName, action.c_str(), bCursorStick ? "stick" : "gamepad button", getEnumName( virtualCursor ) );
        return true;
    }

    bool InputMap::saveToAsset( const AbsolutePath& absPath ) const
    {
        if ( absPath.str().empty() )
            return false;
        XMLDocument doc;
        if ( fillMapDocument( doc ) == false )
            return false;
        return InputMapInternal::saveDocument( doc, absPath );
    }

    bool InputMap::saveToString( string& outText ) const
    {
        XMLDocument doc;
        if ( fillMapDocument( doc ) == false )
            return false;
        outText = doc.saveToString();
        return true;
    }

    bool InputMap::fillMapDocument( XMLDocument& outDoc ) const
    {
        XMLDocument&       doc  = outDoc;
        const XMLNode      root = doc.appendRoot( "InputMap" );
        InputMapRootParams rootParams;
        rootParams._virtualCursor = _def._virtualCursorStick;
        XMLFields::writeProperties( root, rootParams );

        const XMLNode layersNode = root.appendChild( "layers" );
        for ( const hashed_string& layerName : _def._listLayerName )
        {
            writeLayerDef( layersNode, layerName );
        }

        // 액션은 등록 순서대로 쓴다. 그래야 다시 읽은 맵의 액션 순서가 같다.
        bool bAllWritten = true;
        for ( const hashed_string& actionName : _def._listActionName )
        {
            bAllWritten = InputMapXML::writeAction( root, *this, actionName ) && bAllWritten;
        }
        return bAllWritten;
    }

    void InputMap::writeLayerDef( const XMLNode& layersNode, const hashed_string& layerName ) const
    {
        const LayerDef* pLayer = findLayer( layerName );
        if ( pLayer == nullptr )
            return;
        InputMapLayerParams layerParams;
        layerParams._name          = layerName;
        layerParams._priority      = pLayer->_priority;
        layerParams._bEnabled      = pLayer->_bEnabled != SW_FALSE;
        layerParams._bBlockLower   = pLayer->_bBlockLower != SW_FALSE;
        layerParams._bAlwaysOn     = pLayer->_bAlwaysOn != SW_FALSE;
        layerParams._virtualCursor = pLayer->_virtualCursor;
        XMLFields::writeProperties( layersNode.appendChild( "layer" ), layerParams );
    }

    bool InputMap::fillSourceDocument( uint32 sourceIndex, XMLDocument& outDoc ) const
    {
        const SourceRecord& source = _def._listSource[sourceIndex];
        const XMLNode       root   = outDoc.appendRoot( "InputMap" );
        if ( source._bVirtualCursor == SW_TRUE )
        {
            InputMapRootParams rootParams;
            rootParams._virtualCursor = _def._virtualCursorStick;
            XMLFields::writeProperties( root, rootParams );
        }

        vector<hashed_string> listOwnLayer;
        for ( const hashed_string& layerName : _def._listLayerName )
        {
            const LayerDef* pLayer = findLayer( layerName );
            if ( pLayer != nullptr && pLayer->_sourceIndex == sourceIndex )
                listOwnLayer.push_back( layerName );
        }
        if ( listOwnLayer.empty() == false )
        {
            const XMLNode layersNode = root.appendChild( "layers" );
            for ( const hashed_string& layerName : listOwnLayer )
            {
                writeLayerDef( layersNode, layerName );
            }
        }

        // 원래 차례대로 — 자기 정의(지금 맵에 있는 것, 뒤 파일이 덮거나 지운 것), 덮기, 지우기.
        bool                  bAllWritten = true;
        vector<ActionBinding> listBinding;
        for ( const hashed_string& actionName : _def._listActionName )
        {
            const ActionEntry* pEntry      = findAction( actionName );
            const bool         bFromSource = pEntry != nullptr && pEntry->_definition._sourceIndex == sourceIndex;
            if ( bFromSource == false || pEntry->_definition._bOverride == SW_TRUE )
                continue;
            collectBindings( *pEntry, listBinding );
            bAllWritten = InputMapXML::writeActionElement( root, "action", actionName, pEntry->_definition._valueType, listBinding ) && bAllWritten;
        }
        for ( const SourceActionSnapshot& snapshot : source._listShadowed )
        {
            bAllWritten = InputMapXML::writeActionElement( root, "action", snapshot._action, snapshot._valueType, snapshot._listBinding ) && bAllWritten;
        }
        for ( const hashed_string& actionName : _def._listActionName )
        {
            const ActionEntry* pEntry      = findAction( actionName );
            const bool         bFromSource = pEntry != nullptr && pEntry->_definition._sourceIndex == sourceIndex;
            if ( bFromSource == false || pEntry->_definition._bOverride == SW_FALSE )
                continue;
            collectBindings( *pEntry, listBinding );
            bAllWritten = InputMapXML::writeActionElement( root, "override", actionName, pEntry->_definition._valueType, listBinding ) && bAllWritten;
        }
        for ( const hashed_string& actionName : source._listRemove )
        {
            InputMapRemoveParams removeProperties;
            removeProperties._name = actionName;
            XMLFields::writeProperties( root.appendChild( "remove" ), removeProperties );
        }
        return bAllWritten;
    }

    bool InputMap::writeSourceText( uint32 sourceIndex, string& outText ) const
    {
        XMLDocument doc;
        if ( fillSourceDocument( sourceIndex, doc ) == false )
            return false;
        outText = doc.saveToString();
        return true;
    }

    bool InputMap::saveSourceToAsset( uint32 sourceIndex, const AbsolutePath& absPath ) const
    {
        XMLDocument doc;
        if ( fillSourceDocument( sourceIndex, doc ) == false )
            return false;
        return InputMapInternal::saveDocument( doc, absPath );
    }

    /** @brief 입력 맵 에셋 종류입니다(스키마 테스트 · 종류 판정이 이 줄로 파일을 가르고 읽는다). */
    SW_ASSET_TYPE( InputMap, InputMap::kAssetType.withLoader( AssetTypeLoader::of<InputMap>() ) );

    // ------------------------------------------------------------------------------
    // 평가기 · 상태 조회 — update() 가 매 프레임 도는 상태 머신
    // ------------------------------------------------------------------------------
    // 값 질의도 `update` 가 저장한 프레임 값을 읽는다. 바인딩을 다시 평가하면 같은 값의 계산 경로가 둘이 된다.
    float32 InputMap::getAxis1D( const hashed_string& action ) const
    {
        return getVector2D( getActionHandle( action ) )._x;
    }

    float2 InputMap::getVector2D( const hashed_string& action ) const
    {
        return getVector2D( getActionHandle( action ) );
    }

    bool InputMap::isChordDown( const hashed_string& action ) const
    {
        return hasActiveChord( action, false );
    }

    bool InputMap::wasChordTriggered( const hashed_string& action ) const
    {
        return hasActiveChord( action, true );
    }

    bool InputMap::hasActiveChord( const hashed_string& action, bool bTriggerJustPressed ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || _pInput == nullptr )
            return false;

        for ( const BindingEntry& bindingEntry : pEntry->_listBinding )
        {
            const ActionBinding& binding = bindingEntry._binding;
            if ( binding._kind == BindingKind::Chord && isBindingLayerActive( binding ) )
            {
                const Key  modifierKey = static_cast<Key>( binding._arrSlot[0]._controlIndex );
                const Key  triggerKey  = static_cast<Key>( binding._arrSlot[1]._controlIndex );
                const bool bTriggerOk  = bTriggerJustPressed ? wasKeyboardKeyPressed( triggerKey ) : isKeyboardKeyDown( triggerKey );
                if ( isKeyboardKeyDown( modifierKey ) && bTriggerOk )
                    return true;
            }
        }
        return false;
    }

    bool InputMap::isActionToggled( const hashed_string& action ) const
    {
        const ActionEntry* pEntry = findAction( action );
        return pEntry != nullptr && pEntry->_state._bToggleState == SW_TRUE;
    }

    // 이름 질의는 핸들 질의로 넘긴다. 모든 액션은 만들 때 핸들 번호를 받는다(`getOrCreateAction`).
    bool InputMap::wasActionTriggered( const hashed_string& action ) const
    {
        return wasActionTriggered( getActionHandle( action ) );
    }

    bool InputMap::isActionDown( const hashed_string& action ) const
    {
        return isActionDown( getActionHandle( action ) );
    }

    ActionHandle InputMap::getActionHandle( const hashed_string& action ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry != nullptr && pEntry->_handleIndex != ActionHandle::kInvalidIndex )
            return ActionHandle{ pEntry->_handleIndex, pEntry->_generation };
        return ActionHandle{};
    }

    const InputMap::ActionEntry* InputMap::getActionFromHandle( ActionHandle handle ) const
    {
        if ( handle._index < _def._listActionEntry.size() )
        {
            const ActionEntry& entry = _def._listActionEntry[handle._index];
            if ( entry._generation == handle._generation )
                return &entry;
        }
        return nullptr;
    }

    bool InputMap::wasActionTriggered( ActionHandle handle ) const
    {
        const ActionEntry* pEntry = getActionFromHandle( handle );
        return pEntry != nullptr && pEntry->_state._bTriggered == SW_TRUE;
    }

    bool InputMap::isActionDown( ActionHandle handle ) const
    {
        const ActionEntry* pEntry = getActionFromHandle( handle );
        return pEntry != nullptr && pEntry->_state._bDown == SW_TRUE;
    }

    bool InputMap::wasActionPressed( const hashed_string& action ) const
    {
        return wasActionPressed( getActionHandle( action ) );
    }

    bool InputMap::wasActionPressed( ActionHandle handle ) const
    {
        const ActionEntry* pEntry = getActionFromHandle( handle );
        return pEntry != nullptr && pEntry->_state._bPressed == SW_TRUE;
    }

    bool InputMap::tryGetActionPressInstant( ActionHandle handle, InputPressInstant& outInstant ) const
    {
        const ActionEntry* pEntry      = getActionFromHandle( handle );
        const bool         bNotPressed = pEntry == nullptr || pEntry->_state._bPressed == SW_FALSE || _pInput == nullptr;
        if ( bNotPressed )
            return false;
        bool bFound = false;
        for ( const BindingEntry& bindingEntry : pEntry->_listBinding )
        {
            if ( bindingEntry._state._bPressed == SW_FALSE )
                continue;
            const ActionBinding& binding = bindingEntry._binding;
            // 바인딩이 완성된 순간 — 단일 슬롯은 그 슬롯, 조합 키(수정자 + 트리거)·단축키는 이번 프레임에 눌린 슬롯 중 늦은 것이다.
            int32 slotCount = 0;
            if ( binding._kind == BindingKind::SingleSlot || binding._kind == BindingKind::Shortcut )
                slotCount = 1;
            else if ( binding._kind == BindingKind::Chord )
                slotCount = 2;
            bool              bBindingFound = false;
            InputPressInstant bindingInstant{};
            for ( int32 slotIndex = 0; slotIndex < slotCount; ++slotIndex )
            {
                InputPressInstant        slotInstant{};
                const optional<InputKey> userSlot = findUserSlot( binding._arrSlot[slotIndex] );
                if ( userSlot.has_value() == false || _pInput->tryGetPressInstant( *userSlot, slotInstant ) == false )
                    continue;
                if ( bBindingFound == false || slotInstant._frameFraction > bindingInstant._frameFraction )
                    bindingInstant = slotInstant;
                bBindingFound = true;
            }
            if ( bBindingFound == false )
                continue;
            if ( bFound == false || bindingInstant._frameFraction < outInstant._frameFraction )
                outInstant = bindingInstant;
            bFound = true;
        }
        return bFound;
    }

    bool InputMap::wasActionReleased( const hashed_string& action ) const
    {
        return wasActionReleased( getActionHandle( action ) );
    }

    bool InputMap::wasActionReleased( ActionHandle handle ) const
    {
        const ActionEntry* pEntry = getActionFromHandle( handle );
        return pEntry != nullptr && pEntry->_state._bReleased == SW_TRUE;
    }

    float32 InputMap::getActionHeldSeconds( const hashed_string& action ) const
    {
        return getActionHeldSeconds( getActionHandle( action ) );
    }

    float32 InputMap::getActionHeldSeconds( ActionHandle handle ) const
    {
        const ActionEntry* pEntry = getActionFromHandle( handle );
        return pEntry != nullptr ? pEntry->_state._heldSeconds : 0.0f;
    }

    float2 InputMap::getVector2D( ActionHandle handle ) const
    {
        const ActionEntry* pEntry = getActionFromHandle( handle );
        return pEntry != nullptr ? pEntry->_state._currentValue : float2{ 0.0f, 0.0f };
    }

    ActionPhase InputMap::getActionPhase( const hashed_string& action ) const
    {
        return getActionPhase( getActionHandle( action ) );
    }

    ActionPhase InputMap::getActionPhase( ActionHandle handle ) const
    {
        const ActionEntry* pEntry = getActionFromHandle( handle );
        return pEntry != nullptr ? pEntry->_state._currentPhase : ActionPhase::None;
    }

    void InputMap::getDebugActionStates( vector<DebugActionState>& outListState ) const
    {
        outListState.clear();
        outListState.reserve( _def._mapAction.size() );
        for ( const hashed_string& actName : _def._listActionName ) // 디버그 표가 프레임마다 같은 순서로 보이게 저장 순서로
        {
            const ActionEntry* pEntry = findAction( actName );
            if ( pEntry == nullptr )
                continue;
            const ActionEntry& entry = *pEntry;
            DebugActionState   state{};
            state._action      = actName;
            state._layer       = entry._listBinding.empty() ? hashed_string{} : entry._listBinding[0]._binding._layer;
            state._valueType   = entry._definition._valueType;
            state._phase       = entry._state._currentPhase;
            state._value       = entry._state._currentValue;
            state._heldSeconds = entry._state._heldSeconds;
            state._bTriggered  = entry._state._bTriggered == SW_TRUE;
            state._bDown       = entry._state._bDown == SW_TRUE;
            outListState.push_back( state );
        }
    }

    void InputMap::update( float32 deltaSeconds )
    {
        _totalElapsedTime += deltaSeconds;
        _lastDeltaSeconds = deltaSeconds;

        _actionBuffer.update( deltaSeconds ); // 선입력 만료 · 오래된 커맨드 이력 정리

        if ( _pInput == nullptr )
            return;

        const int2 currentMousePosition = _pInput->getMousePosition();

        // 평가를 모두 마친 뒤 콜백을 부른다. 콜백이 액션을 만들거나 지우면(`bind*` · `removeAction`) 평가가 훑던 목록이 바뀌기 때문이다.
        // 순서는 액션 목록(파일 순서)이라 해시 순서와 달리 실행마다 같다. 목록을 지역으로 옮겨 두어 콜백이 `update` 를 다시 불러도 이 순회는 그대로다.
        vector<PendingDispatch> listDispatch = std::move( _listPendingDispatch );
        listDispatch.clear();
        for ( const hashed_string& actionName : _def._listActionName )
        {
            ActionEntry* pEntry = findAction( actionName );
            if ( pEntry == nullptr )
                continue;
            ActionEntry& actionEntry = *pEntry;

            ActionFrameAccum accum{};
            for ( BindingEntry& bindingEntry : actionEntry._listBinding )
            {
                updateBinding( bindingEntry._binding, bindingEntry._state, deltaSeconds, currentMousePosition, accum );
            }

            const bool bPreviousDown        = actionEntry._state._bDown == SW_TRUE;
            actionEntry._state._bDown       = accum._bAnyDown ? SW_TRUE : SW_FALSE;
            actionEntry._state._bPressed    = accum._bAnyPressed ? SW_TRUE : SW_FALSE;
            actionEntry._state._bReleased   = accum._bAnyReleased ? SW_TRUE : SW_FALSE;
            actionEntry._state._bTriggered  = accum._bAnyTriggered ? SW_TRUE : SW_FALSE;
            actionEntry._state._heldSeconds = accum._maxHold;

            // 모디파이어를 적용한다(축 반전, 클램핑 또는 원형 정규화 — 마우스 이동량은 빼고).
            actionEntry._state._currentValue = composeActionValue( accum._totalValue, accum._relativeValue );

            advanceActionPhase( actionEntry, bPreviousDown, accum._bAnyHoldReached );

            // 접근성 토글 — 누른 프레임이나 켜진 동안만 목록을 본다. 토글에서 빠진 액션은 꺼진다.
            const bool bToggleCandidate = actionEntry._state._bPressed == SW_TRUE || actionEntry._state._bToggleState == SW_TRUE;
            if ( bToggleCandidate && getAccessibilitySettings().isToggleAction( actionName ) == false )
                actionEntry._state._bToggleState = SW_FALSE;
            else if ( actionEntry._state._bPressed == SW_TRUE )
                actionEntry._state._bToggleState = ( actionEntry._state._bToggleState == SW_TRUE ) ? SW_FALSE : SW_TRUE;

            // 커맨드 이력 기록
            if ( actionEntry._state._bTriggered == SW_TRUE )
                _actionBuffer.recordTriggered( actionName );

            listDispatch.push_back( PendingDispatch{ actionEntry._handleIndex, actionEntry._generation, bPreviousDown } );
        }

        for ( const PendingDispatch& dispatch : listDispatch )
        {
            // 앞 콜백이 지웠거나(세대가 바뀜) 맵을 갈아 끼웠으면 건너뛴다
            if ( dispatch._index >= _def._listActionEntry.size() || _def._listActionEntry[dispatch._index]._generation != dispatch._generation )
                continue;
            dispatchActionCallbacks( _def._listActionEntry[dispatch._index], dispatch._bPreviousDown );
        }
        _listPendingDispatch = std::move( listDispatch );
    }

    void InputMap::hideFrameEdges()
    {
        for ( ActionEntry& actionEntry : _def._listActionEntry )
        {
            actionEntry._hiddenState = actionEntry._state;
        }
        update( 0.0f );
    }

    void InputMap::restoreFrameEdges()
    {
        for ( ActionEntry& actionEntry : _def._listActionEntry )
        {
            actionEntry._state = actionEntry._hiddenState;
        }
    }

    void InputMap::updateBinding( const ActionBinding& binding, InputBindingState& state, float32 deltaSeconds, const int2& mousePosition, ActionFrameAccum& accum ) const
    {
        // 꺼진 레이어의 바인딩이나 콘솔이 가린 키도 장치를 읽어 눌림을 추적한다. 다시 보이는 프레임에 이미 눌려 있던 입력을 새 누름으로 읽지 않기 위해서다(`InputTriggerEvaluator::advance`).
        const bool bLayerActive = isBindingLayerActive( binding );
        float2     deviceValue{ 0.0f, 0.0f };
        float2     bindingValue{ 0.0f, 0.0f };
        const bool bPhysicalDown = evaluateBindingDown( binding, deviceValue, SlotRead::Device );
        const bool bRawDown      = bLayerActive && evaluateBindingDown( binding, bindingValue, SlotRead::Game );
        if ( binding._bNegate )
        {
            bindingValue._x = -bindingValue._x;
            bindingValue._y = -bindingValue._y;
        }
        InputBindingSample sample;
        sample._mousePosition = mousePosition;
        sample._bDown         = bRawDown;
        sample._bPhysicalDown = bPhysicalDown;
        // 장치는 눌려 있는데 레이어가 켜진 게임이 안 눌림으로 보면 콘솔 · 포커스가 눌린 키를 가린 것이다.
        sample._bLive = bLayerActive && ( bPhysicalDown == false || bRawDown );
        // 문턱은 엔진 설정에서 온 서비스의 것이다(`update` 는 서비스가 붙은 맵만 여기까지 온다).
        const InputTriggerEvaluator& rules = _pInput->getTriggerRules();
        rules.advance( binding, state, deltaSeconds, sample );

        if ( state._bDown == SW_TRUE )
            accum._bAnyDown = true;
        if ( state._bPressed == SW_TRUE )
            accum._bAnyPressed = true;
        if ( state._bReleased == SW_TRUE )
            accum._bAnyReleased = true;
        if ( state._bTriggered == SW_TRUE )
            accum._bAnyTriggered = true;
        accum._maxHold = MathUtil::max( state._heldSeconds, accum._maxHold );
        // 뗀 순간 Completed/Canceled 판정은 바인딩마다 시간(`getEffectiveTriggerTime`)으로 본다. 맵 값과 비교하면 짧은 차지가 Canceled 로 나온다.
        if ( state._heldSeconds >= rules.getHoldTime( binding ) )
            accum._bAnyHoldReached = true;
        InputTriggerEvaluator::endFrame( state );

        if ( bRawDown )
        {
            float2& accumulator = BindingKinds::isRelative( binding ) ? accum._relativeValue : accum._totalValue;
            accumulator._x += bindingValue._x;
            accumulator._y += bindingValue._y;
        }
    }

    void InputMap::advanceActionPhase( ActionEntry& actionEntry, bool bPreviousDown, bool bAnyHoldReached )
    {
        const bool bNewlyDown = bPreviousDown == false && actionEntry._state._bDown == SW_TRUE;
        if ( actionEntry._state._bTriggered == SW_TRUE )
        {
            actionEntry._state._currentPhase = ActionPhase::Triggered;
        }
        else if ( actionEntry._state._bPressed == SW_TRUE || bNewlyDown )
        {
            actionEntry._state._currentPhase = ActionPhase::Started;
        }
        else if ( actionEntry._state._bDown == SW_TRUE )
        {
            actionEntry._state._currentPhase = ActionPhase::Ongoing;
        }
        else if ( actionEntry._state._bReleased == SW_TRUE )
        {
            actionEntry._state._currentPhase = ( actionEntry._state._currentPhase == ActionPhase::Triggered || actionEntry._state._currentPhase == ActionPhase::Ongoing || bAnyHoldReached )
                                                 ? ActionPhase::Completed
                                                 : ActionPhase::Canceled;
        }
        else
        {
            actionEntry._state._currentPhase = ActionPhase::None;
        }
    }

    void InputMap::dispatchActionCallbacks( ActionEntry& actionEntry, bool bPreviousDown )
    {
        // 델리게이트 이벤트 디스패치(Triggered)
        if ( actionEntry._state._bTriggered == SW_TRUE )
            actionEntry._onTriggered.broadcast();

        // 페이즈 델리게이트 디스패치(Phase) — 지금 단계의 목록만 부른다
        if ( actionEntry._state._currentPhase != ActionPhase::None )
            actionEntry._arrOnPhase[static_cast<size_t>( actionEntry._state._currentPhase )].broadcast();

        // 2D 벡터 델리게이트 디스패치
        const bool bHasValue = actionEntry._state._currentValue._x != 0.0f || actionEntry._state._currentValue._y != 0.0f;
        const bool bReleased = bPreviousDown && actionEntry._state._bDown == SW_FALSE;
        if ( bHasValue || bReleased )
            actionEntry._onVector2D.broadcast( actionEntry._state._currentValue );
    }

    float2 InputMap::composeActionValue( const float2& bounded, const float2& relative ) const
    {
        float2 value = bounded;
        if ( getAccessibilitySettings()._bInvertX )
            value._x = -value._x;
        if ( getAccessibilitySettings()._bInvertY )
            value._y = -value._y;
        if ( getAccessibilitySettings()._digitalNormalization == DigitalNormalization::Circular )
        {
            const float32 lengthSq = value._x * value._x + value._y * value._y;
            if ( lengthSq > 1.0f )
            {
                const float32 invLength = 1.0f / MathUtil::sqrt( lengthSq );
                value._x *= invLength;
                value._y *= invLength;
            }
        }
        else
        {
            value._x = MathUtil::clamp( value._x, -1.0f, 1.0f );
            value._y = MathUtil::clamp( value._y, -1.0f, 1.0f );
        }
        return float2{ value._x + relative._x, value._y + relative._y };
    }

    InputBindingState InputMap::makeBindingState( const ActionBinding& binding ) const
    {
        float2            unused{ 0.0f, 0.0f };
        InputBindingState state{};
        state._bPhysicalDown = evaluateBindingDown( binding, unused, SlotRead::Device ) ? SW_TRUE : SW_FALSE;
        return state;
    }

    void InputMap::reseedBindingState( ActionEntry& entry, uint32 bindIndex ) const
    {
        BindingEntry& bindingEntry = entry._listBinding[bindIndex];
        bindingEntry._state        = makeBindingState( bindingEntry._binding );
    }

    void InputMap::rebuildBindingStates( ActionEntry& entry ) const
    {
        for ( BindingEntry& bindingEntry : entry._listBinding )
        {
            bindingEntry._state = makeBindingState( bindingEntry._binding );
        }
    }

    bool InputMap::isKeyboardKeyDown( Key key, SlotRead read ) const
    {
        if ( _pInput == nullptr || usesKeyboardMouse() == false )
            return false;
        if ( read == SlotRead::Device )
            return _pInput->getKeyboard() != nullptr && _pInput->getKeyboard()->isKeyDown( key );
        if ( _bKeyboardFocusIgnored == SW_TRUE )
            return isToolKeyboardHidden() == false && _pInput->getKeyboard() != nullptr && _pInput->getKeyboard()->isKeyDown( key );
        return _pInput->isKeyDown( key );
    }

    bool InputMap::wasKeyboardKeyPressed( Key key ) const
    {
        if ( _pInput == nullptr || usesKeyboardMouse() == false )
            return false;
        if ( _bKeyboardFocusIgnored == SW_TRUE )
            return isToolKeyboardHidden() == false && _pInput->getKeyboard() != nullptr && _pInput->getKeyboard()->wasKeyPressed( key );
        return _pInput->wasKeyPressed( key );
    }

    bool InputMap::isToolKeyboardHidden() const
    {
        return _bReadsToolKeyboard == SW_FALSE && _pInput->getKeyboardFocus() == InputKeyboardFocus::Tool;
    }

    optional<InputKey> InputMap::findUserSlot( const InputKey& slot ) const
    {
        if ( _userDevices.has_value() == false )
            return slot;
        if ( slot._deviceKind != InputDeviceKind::Gamepad )
            return _userDevices->_bKeyboardMouse == SW_TRUE ? optional<InputKey>{ slot } : optional<InputKey>{};
        if ( _userDevices->_padIndex.has_value() == false )
            return nullopt;
        InputKey userSlot     = slot;
        userSlot._deviceIndex = static_cast<uint8>( *_userDevices->_padIndex );
        return userSlot;
    }

    bool InputMap::isSlotDown( const InputKey& slot, SlotRead read ) const
    {
        const optional<InputKey> userSlot = findUserSlot( slot );
        const IInputDevice*      pDevice  = _pInput != nullptr && userSlot.has_value() ? _pInput->getDevice( userSlot->_deviceKind, userSlot->_deviceIndex ) : nullptr;
        if ( pDevice == nullptr )
            return false;
        if ( read == SlotRead::Game && isSlotHiddenByConsole( *userSlot ) )
            return false;
        return pDevice->isControlDown( slot._controlIndex );
    }

    bool InputMap::wasSlotPressed( const InputKey& slot, SlotRead read ) const
    {
        const optional<InputKey> userSlot = findUserSlot( slot );
        const IInputDevice*      pDevice  = _pInput != nullptr && userSlot.has_value() ? _pInput->getDevice( userSlot->_deviceKind, userSlot->_deviceIndex ) : nullptr;
        if ( pDevice == nullptr )
            return false;
        if ( read == SlotRead::Game && isSlotHiddenByConsole( *userSlot ) )
            return false;
        return pDevice->wasControlPressed( slot._controlIndex );
    }

    bool InputMap::isSlotHeldThisFrame( const InputKey& slot, SlotRead read ) const
    {
        return isSlotDown( slot, read ) || wasSlotPressed( slot, read );
    }

    bool InputMap::isSlotHiddenByConsole( const InputKey& slot ) const
    {
        // 포커스를 무시하는 맵(셸 · UI · 에디터)도 도구 포커스 동안의 키는 도구 자신의 맵만 본다.
        if ( _bKeyboardFocusIgnored == SW_TRUE )
            return slot._deviceKind == InputDeviceKind::Keyboard && isToolKeyboardHidden();
        // 개발 콘솔이 입력을 쥔 동안 게임 맵은 키보드 바인딩과 패드 바인딩을 모두 "안 눌림" 으로 본다(패드는 디버그 키 맵이 콘솔 조작에 쓴다).
        if ( slot._deviceKind == InputDeviceKind::Keyboard )
            return _pInput->isKeyVisibleToGame( static_cast<Key>( slot._controlIndex ) ) == false;
        if ( slot._deviceKind == InputDeviceKind::Gamepad )
            return _pInput->isGamepadControlVisibleToGame( slot._deviceIndex, slot._controlIndex ) == false;
        return false;
    }

    bool InputMap::isBaseKeySuppressedByModifier( const ActionBinding& binding, SlotRead read ) const
    {
        if ( _bSuppressBaseActionOnChord == SW_FALSE || binding._arrSlot[0]._deviceKind != InputDeviceKind::Keyboard )
            return false;
        const Key key = static_cast<Key>( binding._arrSlot[0]._controlIndex );
        if ( ModifierKey::findBit( key ) != ModifierKey::None )
            return false;
        const bool bCtrlHeld  = isKeyboardKeyDown( Key::LeftControl, read ) || isKeyboardKeyDown( Key::RightControl, read );
        const bool bAltHeld   = isKeyboardKeyDown( Key::LeftAlt, read ) || isKeyboardKeyDown( Key::RightAlt, read );
        const bool bShiftHeld = isKeyboardKeyDown( Key::LeftShift, read ) || isKeyboardKeyDown( Key::RightShift, read );
        const bool bSuperHeld = isKeyboardKeyDown( Key::LeftSuper, read ) || isKeyboardKeyDown( Key::RightSuper, read );
        if ( bCtrlHeld || bAltHeld )
            return true;
        const bool bNoModifierHeld = bShiftHeld == false && bSuperHeld == false;
        if ( bNoModifierHeld || binding._modifierMask != 0 )
            return false; // 조합 바인딩 자신은 정확 일치(`isShortcutModifierSetExact`)가 맡는다
        // Shift · Super 는 혼자서는 맨 키를 막지 않는다(Shift 달리기 + WASD). 다만 같은 키에 지금 눌린 수정 키와 꼭 맞는 조합 바인딩이 있으면 그것이 이긴다 —
        // 맨 Z 와 Shift+Z 가 함께 발화해 서로 지웠다(배치 회전). 언리얼 Enhanced Input 의 코드 막기(Chord Blocker)와 같은 자리다.
        const uint8 heldMask = static_cast<uint8>( ( bShiftHeld ? ModifierKey::Shift : 0 ) | ( bSuperHeld ? ModifierKey::Super : 0 ) );
        for ( const ActionEntry& entry : _def._listActionEntry )
        {
            for ( const BindingEntry& otherEntry : entry._listBinding )
            {
                const ActionBinding& other    = otherEntry._binding;
                const bool           bSameKey = other._arrSlot[0]._deviceKind == InputDeviceKind::Keyboard && other._arrSlot[0]._controlIndex == binding._arrSlot[0]._controlIndex;
                if ( bSameKey && other._modifierMask == heldMask )
                    return true;
            }
        }
        return false;
    }

    GamepadDevice* InputMap::findBindingPad( const ActionBinding& binding ) const
    {
        const bool           bUserPad = _userDevices.has_value();
        GamepadDevice* const pPad     = bUserPad == false                   ? _pInput->getGamepad( binding._deviceIndex )
                                      : _userDevices->_padIndex.has_value() ? _pInput->getGamepad( *_userDevices->_padIndex )
                                                                            : nullptr;
        return pPad != nullptr && pPad->isConnected() ? pPad : nullptr;
    }

    bool InputMap::evaluateGamepadGyro( const ActionBinding& binding, float2& outValue ) const
    {
        const InputAccessibilitySettings& settings = getAccessibilitySettings();
        if ( settings._gyroMode == GyroAimMode::Off )
            return false;
        const hashed_string& holdAction    = binding._holdAction;
        const bool           bHoldRequired = settings._gyroMode == GyroAimMode::WhileAiming && holdAction.empty() == false;
        if ( bHoldRequired )
        {
            const bool bHeld = settings.isToggleAction( holdAction ) ? isActionToggled( holdAction ) : isActionDown( holdAction );
            if ( bHeld == false )
                return false;
        }

        const GamepadDevice* pPad = findBindingPad( binding );
        float3               rate = pPad != nullptr ? pPad->getGyro() : float3{};
        // 기기 본체의 자이로(폰)는 패드 자이로가 없을 때만 읽는다 — 패드에 꽂은 폰이 같은 회전을 두 번 내지 않는다.
        // 로컬 멀티의 사용자 맵에는 주지 않는다(누구의 기기인지 없다)
        const bool bNoPadRate   = rate._x == 0.0f && rate._y == 0.0f && rate._z == 0.0f;
        const bool bHostBinding = _userDevices.has_value() == false && binding._deviceIndex == 0;
        if ( bNoPadRate && bHostBinding )
        {
            if ( const GamepadDevice* const pHostSlot = _pInput->getGamepad( 0 ) )
                rate = pHostSlot->getDeviceGyro();
        }

        // 마우스 이동과 같은 부호로 낸다(x 오른쪽 +, y 아래 +). 데드존은 두 성분의 크기에 건다.
        const float2  turnRate{ rate._y, -rate._x };
        const float32 speed = MathUtil::sqrt( turnRate._x * turnRate._x + turnRate._y * turnRate._y );
        if ( speed <= binding._deadzone )
            return false;

        const float32 scale = _lastDeltaSeconds * binding._scale * settings._gyroSensitivity;
        outValue            = float2{ turnRate._x * scale * ( settings._bInvertX ? -1.0f : 1.0f ), turnRate._y * scale * ( settings._bInvertY ? -1.0f : 1.0f ) };
        return true;
    }

    bool InputMap::evaluateGamepadStick( const ActionBinding& binding, float2& outValue ) const
    {
        const GamepadDevice* pPad = findBindingPad( binding );
        if ( pPad == nullptr )
            return false;
        const float2 stick = ( binding._stick == GamepadStick::Left ) ? pPad->getLeftStick() : pPad->getRightStick();
        // 한 성분만 내는 바인딩은 다른 성분을 읽지 않는다 — 원형 데드존이 두 성분을 함께 정규화하면 다른 성분이 1D 값에 섞인다.
        float32 stickX = binding._stickAxis == GamepadStickAxis::Y ? 0.0f : stick._x;
        float32 stickY = binding._stickAxis == GamepadStickAxis::X ? 0.0f : stick._y;

        const float32 bindingDeadzone = binding._stickDeadzone.value_or( _pInput->getTriggerRules().getSettings()._stickDeadzone );
        const float32 inDeadzone      = getAccessibilitySettings()._stickDeadzoneOverride >= 0.0f ? getAccessibilitySettings()._stickDeadzoneOverride : bindingDeadzone;
        const float32 outDeadzone     = binding._outerDeadzone > inDeadzone ? binding._outerDeadzone : 1.0f;

        if ( getAccessibilitySettings()._deadzoneShape == DeadzoneShape::Radial )
        {
            const float2 shaped = StickDeadzone::applyRadialDeadzone( float2{ stickX, stickY }, inDeadzone, outDeadzone, binding._responseExponent );
            stickX              = shaped._x;
            stickY              = shaped._y;
        }
        else // Axial
        {
            stickX = InputMapInternal::applyAxialDeadzone( stickX, inDeadzone, outDeadzone, binding._responseExponent );
            stickY = InputMapInternal::applyAxialDeadzone( stickY, inDeadzone, outDeadzone, binding._responseExponent );
        }

        stickX *= getAccessibilitySettings()._gamepadSensitivity._x;
        stickY *= getAccessibilitySettings()._gamepadSensitivity._y;
        if ( BindingKinds::isRelative( binding ) )
        {
            // 이동량으로 쓰는 스틱: 배율과 프레임 시간을 곱하고, 반전은 마우스 이동처럼 여기서 한 번만 적용한다(액션 값 단계는 이동량을 반전하지 않는다).
            // 한 성분만 내는 스틱(확대 같은 1D 액션)은 시점 반전을 받지 않는다 — 반전 설정은 2D 시점 이동의 것이다.
            const float32 frameScale = binding._bScaleByDelta ? _lastDeltaSeconds : 1.0f;
            const bool    bLook      = binding._stickAxis == GamepadStickAxis::Both;
            stickX *= binding._axisScale._x * frameScale * ( bLook && getAccessibilitySettings()._bInvertX ? -1.0f : 1.0f );
            stickY *= binding._axisScale._y * frameScale * ( bLook && getAccessibilitySettings()._bInvertY ? -1.0f : 1.0f );
        }
        // 한 성분만 내는 바인딩은 그 성분이 1D 값(x)이다 — getAxis1D 가 x 를 읽는다.
        if ( binding._stickAxis == GamepadStickAxis::X )
        {
            stickY = 0.0f;
        }
        else if ( binding._stickAxis == GamepadStickAxis::Y )
        {
            stickX = stickY;
            stickY = 0.0f;
        }
        outValue = float2{ stickX, stickY };
        return ( stickX != 0.0f || stickY != 0.0f );
    }

    bool InputMap::evaluateVirtualJoystick( const ActionBinding& binding, float2& outValue, SlotRead read ) const
    {
        const bool bActivationDown = isSlotDown( binding._arrSlot[0], read );

        if ( bActivationDown == false )
        {
            binding._bJoystickAnchored = SW_FALSE;
            return false;
        }

        const int2   currentTilePosition = _pInput->getMousePosition();
        const float2 currentPosition     = currentTilePosition.toFloat2();

        // 앵커는 고정 좌표가 아니라 활성화 버튼을 처음 누른 지점에 놓는다(모바일 온스크린 스틱에서 흔한 방식).
        if ( binding._bJoystickAnchored == false )
        {
            binding._joystickAnchor    = currentPosition;
            binding._bJoystickAnchored = SW_TRUE;
        }

        outValue = VirtualJoystick::computeVector( binding._joystickAnchor, currentPosition, binding._scale, binding._deadzone, binding._outerDeadzone );
        return ( outValue._x != 0.0f || outValue._y != 0.0f );
    }

    bool InputMap::isShortcutModifierSetExact( const ActionBinding& binding, SlotRead read ) const
    {
        // 요구한 키만 보면 Ctrl+Shift+Z 가 Ctrl+Z 도 함께 발화시킨다. 눌린 수정 키 집합이 마스크와 같아야 한다.
        // 방아쇠 키 자신이 수정 키(Ctrl+LeftShift)면 그 키는 늘 눌려 있으므로 비교에서 뺀다.
        const bool bKeyboardTrigger = binding._arrSlot[0]._deviceKind == InputDeviceKind::Keyboard;
        const Key  triggerKey       = static_cast<Key>( binding._arrSlot[0]._controlIndex );
        for ( const ModifierKey::Info& family : ModifierKey::kArrInfo )
        {
            const bool bTriggerInFamily = triggerKey == family._left || triggerKey == family._right;
            if ( bKeyboardTrigger && bTriggerInFamily )
                continue;
            const bool bRequired = ( binding._modifierMask & family._bit ) != 0;
            const bool bHeld     = isKeyboardKeyDown( family._left, read ) || isKeyboardKeyDown( family._right, read );
            if ( bRequired != bHeld )
                return false;
        }
        return true;
    }

    // 긴 케이스(스틱 · 가상 조이스틱 · 단축키 수정 키)는 함수로 뺐고, 남은 것은 종류마다 짧은 switch 디스패처라 나누지 않는다.
    bool InputMap::evaluateBindingDown( const ActionBinding& binding, float2& outValue, SlotRead read ) const
    {
        if ( _pInput == nullptr )
            return false;
        // 이동량과 "아무 키" 신호는 눌려 있는 상태가 없어 이어 갈 장치 눌림이 없다. 있는 척하면 다음 신호가 새 누름이 아닌 것으로 읽힌다.
        const bool bPointerMotion  = binding._kind == BindingKind::MouseDelta2D || binding._kind == BindingKind::GamepadGyro2D;
        const bool bHasNoDownState = bPointerMotion || binding._kind == BindingKind::MouseWheel1D || binding._kind == BindingKind::AnyKey;
        if ( read == SlotRead::Device && bHasNoDownState )
            return false;

        switch ( binding._kind )
        {
            case BindingKind::SingleSlot:
            {
                if ( isSlotHeldThisFrame( binding._arrSlot[0], read ) && isBaseKeySuppressedByModifier( binding, read ) == false )
                {
                    outValue = float2{ 1.0f, 0.0f };
                    return true;
                }
                return false;
            }
            case BindingKind::Axis1DComposite:
            {
                float32 axisValue = 0.0f;
                if ( isSlotHeldThisFrame( binding._arrSlot[0], read ) )
                    axisValue -= 1.0f;
                if ( isSlotHeldThisFrame( binding._arrSlot[1], read ) )
                    axisValue += 1.0f;
                outValue = float2{ axisValue, 0.0f };
                return axisValue != 0.0f;
            }
            case BindingKind::Vector2DComposite:
            {
                float2 kbdVector{ 0.0f, 0.0f };
                if ( isSlotHeldThisFrame( binding._arrSlot[0], read ) )
                    kbdVector._y += 1.0f;
                if ( isSlotHeldThisFrame( binding._arrSlot[1], read ) )
                    kbdVector._y -= 1.0f;
                if ( isSlotHeldThisFrame( binding._arrSlot[2], read ) )
                    kbdVector._x -= 1.0f;
                if ( isSlotHeldThisFrame( binding._arrSlot[3], read ) )
                    kbdVector._x += 1.0f;

                const float32 lengthSq = kbdVector._x * kbdVector._x + kbdVector._y * kbdVector._y;
                if ( getAccessibilitySettings()._digitalNormalization == DigitalNormalization::Circular && lengthSq > 1.0f )
                {
                    const float32 invLength = 1.0f / MathUtil::sqrt( lengthSq );
                    kbdVector._x *= invLength;
                    kbdVector._y *= invLength;
                }
                outValue = kbdVector;
                return ( kbdVector._x != 0.0f || kbdVector._y != 0.0f );
            }
            case BindingKind::GamepadStick2D:
            {
                return evaluateGamepadStick( binding, outValue );
            }
            case BindingKind::Chord:
            {
                if ( isSlotHeldThisFrame( binding._arrSlot[0], read ) && isSlotHeldThisFrame( binding._arrSlot[1], read ) ) // 한 프레임 안에 눌렀다 뗀 것도 누름이다(단일 슬롯과 같다)
                {
                    outValue = float2{ 1.0f, 0.0f };
                    return true;
                }
                return false;
            }
            case BindingKind::MouseDelta2D:
            {
                const float2  movement = _pInput->getMouse() != nullptr && usesKeyboardMouse() ? _pInput->getMouse()->getMovementDelta() : float2{};
                const float32 rdx      = movement._x;
                const float32 rdy      = movement._y;
                outValue._x            = rdx * binding._scale * getAccessibilitySettings()._mouseSensitivity._x * ( getAccessibilitySettings()._bInvertX ? -1.0f : 1.0f );
                outValue._y            = rdy * binding._scale * getAccessibilitySettings()._mouseSensitivity._y * ( getAccessibilitySettings()._bInvertY ? -1.0f : 1.0f );
                return ( rdx != 0.0f || rdy != 0.0f );
            }
            case BindingKind::MouseWheel1D:
            {
                const float32 wheel = usesKeyboardMouse() ? _pInput->getMouseWheel() : 0.0f;
                outValue            = float2{ wheel * binding._scale, 0.0f };
                return wheel != 0.0f;
            }
            case BindingKind::VirtualJoystick2D:
            {
                return evaluateVirtualJoystick( binding, outValue, read );
            }
            case BindingKind::GamepadGyro2D:
            {
                return evaluateGamepadGyro( binding, outValue );
            }
            case BindingKind::Shortcut:
            {
                // 포커스를 무시하는 맵에서 게임 눈과 장치 눈의 차이는 도구 포커스 가림뿐이다. Ctrl · Alt 조합은 글자가 아니라 그 가림을 걷는다(`setToolShortcutReader`).
                const bool     bNonTextChord = ( binding._modifierMask & ( ModifierKey::Ctrl | ModifierKey::Alt ) ) != 0;
                const SlotRead chordRead     = read == SlotRead::Game && _bReadsToolShortcut == SW_TRUE && _bKeyboardFocusIgnored == SW_TRUE && bNonTextChord ? SlotRead::Device : read;
                if ( isShortcutModifierSetExact( binding, chordRead ) == false )
                    return false;

                if ( isSlotHeldThisFrame( binding._arrSlot[0], chordRead ) )
                {
                    outValue = float2{ 1.0f, 0.0f };
                    return true;
                }
                return false;
            }
            case BindingKind::AnyKey:
            {
                const bool bAny = _pInput->wasAnyInputPressed();
                if ( bAny )
                    outValue = float2{ 1.0f, 0.0f };
                return bAny;
            }
            case BindingKind::Count:
            {
                // `Count` 는 바인딩이 가질 수 없는 값이다. 매 프레임 도는 경로라 로그는 남기지 않고 개발 빌드에서 단언으로 멈춘다.
                SW_ASSERT( false );
                return false;
            }
        }
    }

    bool InputMap::isBindingLayerActive( const ActionBinding& binding ) const
    {
        if ( binding._cachedLayerIndex == ActionBinding::kInvalidLayerIndex )
        {
            auto it = _def._mapLayer.find( binding._layer );
            if ( it != _def._mapLayer.end() )
                binding._cachedLayerIndex = it->second;
        }

        if ( binding._cachedLayerIndex != ActionBinding::kInvalidLayerIndex && _listLayerStack.empty() )
            return isLayerRequested( _def._listLayerEntry[binding._cachedLayerIndex] );

        return isLayerEnabled( binding._layer );
    }

    bool InputMap::isLayerEnabled( const hashed_string& layer ) const
    {
        const LayerDef* pLayer = findLayer( layer );
        if ( pLayer == nullptr || isLayerRequested( *pLayer ) == false )
            return false;
        if ( pLayer->_bAlwaysOn == SW_TRUE )
            return true;

        if ( _listLayerStack.empty() == false )
        {
            for ( auto it = _listLayerStack.rbegin(); it != _listLayerStack.rend(); ++it )
            {
                if ( it->_name == layer )
                    return true;
                const LayerDef* pTopLayer    = findLayer( it->_name );
                const bool      bLayerBlocks = pTopLayer != nullptr && pTopLayer->_bBlockLower == SW_TRUE;
                if ( it->_bBlockLower || bLayerBlocks )
                    return false;
            }
            return false;
        }

        return true;
    }

    InputActionBuffer::InputActionBuffer()
        : _listBufferedAction{}
        , _listCommandHistory{}
        , _elapsedSeconds{ 0.0f }
    {
    }

    void InputActionBuffer::clear()
    {
        _elapsedSeconds = 0.0f;
        _listBufferedAction.clear();
        _listCommandHistory.clear();
    }

    void InputActionBuffer::update( float32 deltaSeconds )
    {
        _elapsedSeconds += deltaSeconds;
        for ( BufferedActionItem& item : _listBufferedAction )
        {
            (void)item._expiry.update( RealSeconds{ deltaSeconds } ); // 지우기는 앞에서부터라 끝남은 아래 isActive 로 본다
        }
        while ( _listBufferedAction.empty() == false && _listBufferedAction.front()._expiry.isActive() == false )
        {
            _listBufferedAction.popFront();
        }
        while ( _listCommandHistory.empty() == false && ( _elapsedSeconds - _listCommandHistory.front()._timestamp ) > kHistorySeconds.toSecondsFloat32() )
        {
            _listCommandHistory.popFront();
        }
    }

    void InputActionBuffer::recordTriggered( const hashed_string& action )
    {
        CommandHistoryEntry entry;
        entry._action    = action;
        entry._timestamp = _elapsedSeconds;
        _listCommandHistory.push( entry );
    }

    void InputActionBuffer::bufferAction( const hashed_string& action, Duration expiration )
    {
        if ( action.empty() )
            return;

        BufferedActionItem item;
        item._action = action;
        item._expiry.start( expiration );
        _listBufferedAction.push( item );
    }

    bool InputActionBuffer::consumeBufferedAction( const hashed_string& action )
    {
        for ( BufferedActionItem& item : _listBufferedAction )
        {
            if ( item._action == action && item._expiry.isActive() )
            {
                item._expiry.clear();
                return true;
            }
        }
        return false;
    }

    bool InputActionBuffer::wasCommandSequenceTriggered( const vector<hashed_string>& listSequence, Duration maxWindow ) const
    {
        if ( listSequence.empty() || _listCommandHistory.size() < listSequence.size() )
            return false;

        const float32 maxWindowSeconds = maxWindow.toSecondsFloat32(); // 이력 시각은 누적기와 같은 float

        const size_t seqCount   = listSequence.size();
        size_t       matchIndex = seqCount;
        float32      lastTime   = 0.0f;

        for ( int32 index = static_cast<int32>( _listCommandHistory.size() ) - 1; index >= 0; --index )
        {
            const CommandHistoryEntry& historyEntry = _listCommandHistory[static_cast<uint32>( index )];

            if ( matchIndex == seqCount )
            {
                if ( historyEntry._action == listSequence[seqCount - 1] )
                {
                    lastTime = historyEntry._timestamp;
                    --matchIndex;
                    if ( matchIndex == 0 )
                        return true;
                }
            }
            else
            {
                if ( ( lastTime - historyEntry._timestamp ) > maxWindowSeconds )
                    return false;

                if ( historyEntry._action == listSequence[matchIndex - 1] )
                {
                    --matchIndex;
                    if ( matchIndex == 0 )
                        return true;
                }
            }
        }
        return matchIndex == 0;
    }

    bool InputActionBuffer::wasCommandPatternTriggered( const hashed_string& pattern, Duration maxWindow ) const
    {
        string_view patternText = pattern.view();
        if ( patternText.empty() || _listCommandHistory.empty() )
            return false;

        vector<hashed_string> listExpected;
        string                actionToken;

        for ( const utf8 character : patternText )
        {
            if ( character == '2' )
                listExpected.push_back( "Down" );
            else if ( character == '3' )
                listExpected.push_back( "DownRight" );
            else if ( character == '6' )
                listExpected.push_back( "Right" );
            else if ( character == '4' )
                listExpected.push_back( "Left" );
            else if ( character == '1' )
                listExpected.push_back( "DownLeft" );
            else if ( character == '7' )
                listExpected.push_back( "UpLeft" );
            else if ( character == '8' )
                listExpected.push_back( "Up" );
            else if ( character == '9' )
                listExpected.push_back( "UpRight" );
            else
                actionToken.push_back( character );
        }

        if ( actionToken.empty() == false )
            listExpected.push_back( hashed_string( actionToken ) );

        if ( listExpected.empty() )
            return false;

        return wasCommandSequenceTriggered( listExpected, maxWindow );
    }

    // InputAccessibilitySettings — 플레이어마다의 입력 설정(토글 액션 목록).

    InputAccessibilitySettings::InputAccessibilitySettings()
        : _mouseSensitivity{ 1.0f, 1.0f }
        , _gamepadSensitivity{ 1.0f, 1.0f }
        , _stickDeadzoneOverride{ -1.0f }
        , _gyroSensitivity{ 1.0f }
        , _deadzoneShape{ DeadzoneShape::Radial }
        , _digitalNormalization{ DigitalNormalization::Circular }
        , _gyroMode{ GyroAimMode::WhileAiming }
        , _bInvertX{ SW_FALSE }
        , _bInvertY{ SW_FALSE }
        , _listToggleAction{}
    {
    }

    void InputAccessibilitySettings::setToggleAction( const hashed_string& action, bool bToggle )
    {
        if ( action.empty() )
            return;
        if ( bToggle == false )
        {
            (void)VectorUtil::removeSingle( _listToggleAction, action ); // 없으면 지울 것이 없다
            return;
        }
        VectorUtil::addUnique( _listToggleAction, action );
    }

    bool InputAccessibilitySettings::isToggleAction( const hashed_string& action ) const
    {
        return VectorUtil::contains( _listToggleAction, action );
    }
} // namespace sw
